#!/usr/bin/env python3
"""Tests of NESTang in the simulator. See README.md in this directory.

  run_tests.py                quick regression set, 30 minutes on a busy computer
  run_tests.py --full         also the EEPROM saves and all games in test_roms/, an hour or more
  run_tests.py 016a 024a      only these games: start, screenshots, and a state test if the mapper has save states
  run_tests.py --shots 4000,8000 016a      screenshots 4 and 8 seconds after loading, no state test
"""
import argparse, glob, os, re, shutil, struct, subprocess, sys, time, zipfile, zlib
from concurrent.futures import ThreadPoolExecutor, as_completed

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.dont_write_bytecode = True
sys.path.insert(0, HERE)
from make_eeprom_rom import make_rom

# Games of the quick set. They are not in git, and are looked up in test_roms/ and in the --roms directory.
SMB, SMB3 = 'Super Mario Bros. (PC10).nes', 'Super Mario Bros. 3 (PC10).nes'
CV3, CRISIS = "Castlevania III - Dracula's Curse (U) [!].nes", '023b'
STATE_FRAMES = 12
MENU_FRAMES = 40            # this many frames after loading a state must repeat the ones after saving it
NOT_FOUND = 'game not found'
FIRMWARE_ADDR = 0x500000    # in the flash


def find_rom(name):
    if os.path.isfile(name): return os.path.abspath(name)
    pat = glob.escape(name) + ' *.nes' if re.fullmatch(r'\d{3}[a-z]', name) else glob.escape(name)
    for d in (os.path.join(ROOT, 'test_roms', '*'), glob.escape(os.path.expanduser(opt.roms))):
        m = sorted(glob.glob(os.path.join(d, pat)))
        if m: return m[0]
    return None


def load_ms(data):          # simulated time at which the game has been loaded, with the presses in simulate()
    return 1520 + len(data) / 1024 * 6.1


def new_card(tag, data):
    """An SD card image with only this game, always under the name game.nes"""
    img, rom = f'{opt.out}/{tag}.img', f'{opt.out}/{tag}.nes'
    with open(rom, 'wb') as f: f.write(data)
    if os.path.exists(img): os.remove(img)
    with open(img, 'wb') as f: f.truncate(64 << 20)
    subprocess.run(['mformat', '-i', img, '-F', '::'], check=True)
    subprocess.run(['mcopy', '-i', img, rom, '::game.nes'], check=True)
    os.remove(rom)
    return img


START = ('--press', '500:a', '--press', '1150:down:60', '--press', '1500:a')


def simulate(tag, img, args, start=START, firmware=None):
    """Start the simulator, choose the first game in the menu, and return its log"""
    log = f'{opt.out}/{tag}.log'
    cmd = [opt.sim, '--firmware', firmware or opt.firmware, '--sd', img, '--headless', '--sd-rw', '--fast-boot', '--skip', '100', *start] + [str(a) for a in args]
    with open(log, 'w') as f:
        # nes2hdmi.sv reads background.txt from the current directory
        subprocess.run(cmd, cwd=ROOT + '/src/assets', stdout=f, stderr=subprocess.STDOUT, timeout=opt.timeout)
    text = open(log, errors='replace').read()
    if 'simulated in' not in text: raise RuntimeError('the simulator stopped early, see ' + log)
    if start and 'ROM loading finished, mapper' not in text: raise RuntimeError('the game did not load, see ' + log)
    return text


def rom_data(name):
    p = find_rom(name)
    if not p: raise FileNotFoundError(NOT_FOUND)
    return p, open(p, 'rb').read()


# ---- the tests. Each returns (passed, details)

def game_test(tag, name):
    """Start a game and take screenshots. Then a state test, if its mapper has save states"""
    path, data = rom_data(name)
    t = load_ms(data)
    shots = [t + float(x) for x in opt.shots.split(',')] if opt.shots else [t + 1500, t + 3200]
    args = ['--skip', 4]
    for i, s in enumerate(shots): args += ['--shot', f'{s:.0f}:{opt.out}/{tag}_{i}.bmp']
    states = not opt.shots and os.sep + '2_no_save_states' + os.sep not in path
    args += ['--state-test', f'{shots[-1]:.0f}:{STATE_FRAMES}'] if states else ['--ms', f'{shots[-1] + 110:.0f}']
    text = simulate(tag, new_card(tag, data), args)
    mapper = re.search(r'finished, mapper (\d+)', text).group(1)
    if not states: return True, f'mapper {mapper}, started; look at the pictures'
    m = re.search(r'\d+ of \d+ frames are the same', text)
    bad = re.findall(r'\[state\] FAIL: (.*)', text)
    return '[state] PASSED' in text and not bad, f'mapper {mapper}, {m.group(0) if m else "no result"}' + ''.join('; not: ' + b for b in bad)


def read_frames(f):         # (what happened before and in this frame, what happened in this frame, ms)
    return [(a[2], a[3], float(a[4])) for a in (l.split() for l in open(f)) if len(a) == 5]


def freeze_test(tag, name):
    """Freezing the NES again and again must not change what it does"""
    _, data = rom_data(name)
    t = load_ms(data)
    logs = []
    for i, extra in enumerate(([], ['--freeze-test', f'{t + 200:.0f}:3000'])):
        logs.append(f'{opt.out}/{tag}_{i}.txt')
        simulate(f'{tag}_{i}', new_card(f'{tag}_{i}', data), ['--ms', f'{t + 1300:.0f}', '--nes-log', logs[i]] + extra)
    a, b = map(read_frames, logs)
    n = min(len(a), len(b))
    same = sum(x[0] == y[0] for x, y in zip(a, b))
    delay = b[n - 1][2] - a[n - 1][2] if n else 0
    return n >= 30 and same == n and delay > 0, f'{same} of {n} frames are the same, stopped for {delay:.1f} ms in total'


def pad_test(tag, name):
    """The same buttons on an NES and on an SNES controller must do exactly the same. If controller_snes.v does not recognize the
    NES controller, it takes the zeros after the 8 buttons for more buttons, and autofire is always on"""
    _, data = rom_data(name)
    t = load_ms(data) + 300
    logs = []
    for pad, a, b in ('snes', 'b', 'y'), ('nes', 'a', 'b'):
        logs.append(f'{opt.out}/{tag}_{pad}.txt')
        start = [x.replace(':a', ':' + a) for x in START]
        args = ['--pad', pad, '--ms', f'{t + 2600:.0f}', '--nes-log', logs[-1]]
        for ms, buttons, d in ((100, 'start', 100), (700, 'right+' + a, 300), (1100, 'left+' + b, 200), (1400, 'select+right', 60),
                               (1900, 'select+right', 60), (2300, f'{a}+{b}+up+down', 100)):
            args += press(t + ms, buttons, d)
        simulate(f'{tag}_{pad}', new_card(f'{tag}_{pad}', data), args, start)
    x, y = map(read_frames, logs)
    same = sum(i[0] == j[0] for i, j in zip(x, y))
    return len(x) == len(y) == same and same >= 90, f'{same} of {max(len(x), len(y))} frames are the same with an NES and an SNES controller'


def menu_presses(t, item):      # open the menu in the game, go down to an item and choose it
    p = ['--press', f'{t:.0f}:select+right:60']
    for i in range(item): p += ['--press', f'{t + 450 + 150 * i:.0f}:down:50']
    return p + ['--press', f'{t + 500 + 150 * item:.0f}:a:60']


def press(t, buttons, ms=60):   # the names are those of a Super Nintendo controller: b is A of the NES, y is B
    return ['--press', f'{t:.0f}:{buttons}:{ms}']


def same_pixels(screen, data, rows=range(224)):
    """How many of the NES pixels in these lines of a --shot file are as in the 256x240 picture of the firmware"""
    with open(screen, 'rb') as f: h = f.read()
    start, wd, ht, bpp = struct.unpack('<I', h[10:14])[0], *struct.unpack('<ii', h[18:26]), struct.unpack('<H', h[28:30])[0] // 8
    row, same = (wd * bpp + 3) & ~3, 0
    for y in rows:              # the TV shows lines 8-231
        sy = (2 * y + 1) * 720 // 448
        if ht > 0: sy = ht - 1 - sy
        for x in range(256):
            p = start + sy * row + (160 + (2 * x + 1) * 960 // 512) * bpp
            c = data[310 + (239 - (y + 8)) * 256 + x]
            same += h[p:p + 3] == data[54 + c * 4:57 + c * 4]
    return same


def slots_test(tag, name):
    """The 10 slots for save states. "save": two saves, the picture of each, B goes back. "overwrite": the question, and what is
    replaced. "full": the state fits on the card, but not its picture. "fceux": a state that FCEUX wrote is loaded, with its picture. "own":
    the board's own file for FCEUX is loaded if there is no other"""
    _, data = rom_data(SMB)
    t = load_ms(data) + 1500
    SAVE, LOAD = 2, 3
    img = new_card(tag, data)
    get = lambda n: subprocess.run(['mtype', '-i', img, '::saves/' + n], capture_output=True).stdout
    put = lambda n, d: subprocess.run(['mcopy', '-o', '-i', img, '-', '::' + n], input=d, check=True)
    clean = lambda: subprocess.run(['fsck.vfat', '-n', img], capture_output=True).returncode == 0
    good = lambda n: get(n)[:4] == b'NESS' and len(get(n)) == 20932 and get(n + '.bmp')[:2] == b'BM' and len(get(n + '.bmp')) == 61750
    if name == 'save':
        shot = lambda t, n: ['--shot', f'{t:.0f}:{opt.out}/{tag}_{n}.bmp']
        u = t + 3800            # Super Mario Bros. shows its demo later, so both pictures differ
        v = u + 3400
        text = simulate(tag, img, ['--skip', 5] + menu_presses(t, SAVE) + press(t + 1700, 'a') + press(t + 3200, 'start') +
                        menu_presses(u, SAVE) + press(u + 1700, 'a') +
                        menu_presses(v, LOAD) + shot(v + 2300, 'second') + press(v + 2450, 'up') + shot(v + 3400, 'first') +
                        press(v + 3600, 'y') + shot(v + 4000, 'back') + ['--ms', f'{v + 4300:.0f}'])
        if not good('game.ss1') or not good('game.ss2'): return False, 'NO GOOD FILES'
        a, b = get('game.ss1.bmp'), get('game.ss2.bmp')
        rows = range(28, 180)   # between the lines of text
        n = [same_pixels(f'{opt.out}/{tag}_{x}.bmp', d, rows) for x, d in (('first', a), ('second', b))]
        full = len(rows) * 256
        ok = min(n) >= full * 0.995 and a != b and clean() and 'Loaded state' not in text
        return ok, f'pictures on the screen: {n[0]} and {n[1]} of {full} pixels right, ' + ('both different' if a != b else 'THE SAME TWICE') + ('' if clean() else ', ERRORS ON THE CARD')
    subprocess.run(['mmd', '-i', img, '::saves'], check=True)
    if name in ('fceux', 'own'):    # fceux: slot 1 is a state of the board that cannot be loaded, so the one of FCEUX must be taken
        import fcs_test, zlib
        state = fcs_test.native(rom_data(SMB)[0], 1)[1]     # needs FCEUX
        size, version, packed = struct.unpack('<III', state[4:16]); d = state[16:] if packed == 0xffffffff else zlib.decompress(state[16:])
        if name == 'own':       # with the mark of the board, at the start of section 1
            assert d[0] == 1
            d = b'\x01' + struct.pack('<I', struct.unpack('<I', d[1:5])[0] + 12) + b'NEST' + struct.pack('<II', 4, 1) + d[5:]
            size = len(d)
        else: put('saves/game.ss1', b'old')
        z = zlib.compress(d) if name == 'fceux' else d      # the board does not compress
        put('saves/game.fc1', b'FCSX' + struct.pack('<III', size, version, len(z) if name == 'fceux' else 0xffffffff) + z)
        u = t + 4500
        text = simulate(tag, img, menu_presses(t, LOAD) + ['--shot', f'{u - 100:.0f}:{opt.out}/{tag}.bmp'] + press(u, 'a') + ['--save-state', f'{u + 1500:.0f}:{opt.out}/{tag}.ss1', '--ms', f'{u + 1700:.0f}'])
        if name == 'own': return 'Loaded state' in text, 'state ' + ('loaded' if 'Loaded state' in text else 'NOT LOADED')
        pos = 0; picture = None
        while pos + 5 <= size:
            n = struct.unpack('<I', d[pos + 1:pos + 5])[0]
            if d[pos] == 8: picture = d[pos + 5:pos + 5 + n]
            pos += 5 + n
        # as a .bmp of the firmware, for same_pixels()
        with open(ROOT + '/firmware/firmware.c') as f: colors = re.search(r'screenshot_colors\[64\] = \{(.*?)\}', f.read(), re.S)[1]
        colors = b''.join(struct.pack('<I', int(c, 16)) for c in re.findall(r'0x([0-9a-fA-F]{6})', colors)); assert len(colors) == 256
        b = bytes(54) + colors + b''.join(bytes(c & 63 for c in picture[y * 256:y * 256 + 256]) for y in range(239, -1, -1))
        rows = range(28, 180); n = same_pixels(f'{opt.out}/{tag}.bmp', b, rows)
        ok = 'Loaded state' in text and n >= len(rows) * 256 * 0.995
        return ok, f'picture of FCEUX: {n} of {len(rows) * 256} pixels right, ' + ('state loaded' if 'Loaded state' in text else 'NOT LOADED')
    if name == 'overwrite':     # all slots are used: it starts with slot 1
        for i in range(10): put(f'saves/game.ss{i}', b'old'); put(f'saves/game.ss{i}.bmp', b'old')
        keys = press(t + 1900, 'a') + press(t + 2300, 'y') + press(t + 2700, 'down') + press(t + 3300, 'a') + press(t + 3700, 'a')
        text = simulate(tag, img, menu_presses(t, SAVE) + keys + ['--ms', f'{t + 5600:.0f}'])
        kept = [i for i in range(10) if get(f'game.ss{i}') == b'old' and get(f'game.ss{i}.bmp') == b'old']
        return good('game.ss2') and kept == [0, 1] + list(range(3, 10)) and clean(), f'slot 2 is ' + ('new' if good('game.ss2') else 'WRONG') + f', not changed: {kept}'
    put('saves/game.ss1', b'x'); put('saves/game.ss1.bmp', b'x' * 1000)
    free = int(re.search(r'([\d ]+) bytes free', subprocess.run(['mdir', '-i', img, '::'], capture_output=True, text=True).stdout)[1].replace(' ', ''))
    put('fill', bytes(free - 45000))
    text = simulate(tag, img, menu_presses(t, SAVE) + press(t + 1900, 'a') + ['--ms', f'{t + 3300:.0f}'])
    s, p = get('game.ss2'), get('game.ss2.bmp')
    ok = s[:4] == b'NESS' and len(s) == 20932 and not p and get('game.ss1') == b'x' and clean()
    return ok, f'state of {len(s)} bytes, picture of {len(p)}, card ' + ('clean' if clean() else 'WITH ERRORS')


def menu_test(tag, name):
    """Save and load a state with the menu, then start again with the same card and load it again"""
    _, data = rom_data(name)
    t = load_ms(data) + 2000
    SAVE, LOAD = 2, 3           # position in the menu
    img = new_card(tag, data)
    when = lambda text, what: float(re.search(r'([\d.]+) ms\] ' + what + ' state', text).group(1))
    a_text = simulate(tag + '_1', img, menu_presses(t, SAVE) + press(t + 1700, 'a') + menu_presses(t + 4000, LOAD) + press(t + 5900, 'a') +
                      ['--ms', f'{t + 7300:.0f}', '--nes-log', f'{opt.out}/{tag}_1.txt'])
    b_text = simulate(tag + '_2', img, menu_presses(t, LOAD) + press(t + 1900, 'a') + ['--ms', f'{t + 3300:.0f}', '--nes-log', f'{opt.out}/{tag}_2.txt'])
    first, second = read_frames(f'{opt.out}/{tag}_1.txt'), read_frames(f'{opt.out}/{tag}_2.txt')
    ok, info = True, []
    for what, text, frames in (('same run', a_text, first), ('after a restart', b_text, second)):
        loaded, best = when(text, 'Loaded'), (0, 0)
        for j, y in enumerate(frames):
            if not loaded - 60 < y[2] < loaded + 140: continue
            for i, x in enumerate(first):
                if x[1] != y[1] or (frames is first and x[2] >= loaded - 60): continue
                n = 0
                while i + n < len(first) and j + n < len(frames) and first[i + n][1] == frames[j + n][1]: n += 1
                best = max(best, (n, len({f[1] for f in frames[j:j + n]})))
        ok &= best[0] >= MENU_FRAMES and best[1] > 1
        info.append(f'{what}: {best[0]} frames repeated, {best[1]} of them different')
    clean = subprocess.run(['fsck.vfat', '-n', img], capture_output=True).returncode == 0
    return ok and clean, ', '.join(info) + ('' if clean else ', ERRORS ON THE CARD')


def shot_test(tag, name):
    """"5) Save screenshot" twice. The files must show the same as the screen (the game must stand still there), and a card that is full must stay clean"""
    _, data = rom_data(name)
    t, SHOT = load_ms(data) + 2500, 4
    img = new_card(tag, data)
    subprocess.run(['mmd', '-i', img, '::screenshots'], check=True)
    for n in ('game-007.bmp', 'game-2-050.bmp', 'game-abc.bmp'):       # only the first one counts
        subprocess.run(['mcopy', '-i', img, '-', '::screenshots/' + n], input=b'x', check=True)
    # save, close the message, choose it again
    keys = menu_presses(t, SHOT) + ['--press', f'{t + 3000:.0f}:a:60']
    for i in range(4): keys += ['--press', f'{t + 3700 + 150 * i:.0f}:down:50']
    keys += ['--press', f'{t + 4400:.0f}:a:60']
    text = simulate(tag, img, ['--skip', 4, '--shot', f'{t - 250:.0f}:{opt.out}/{tag}.bmp', '--ms', f'{t + 6500:.0f}'] + keys)
    get = lambda n: subprocess.run(['mtype', '-i', img, '::screenshots/' + n], capture_output=True).stdout
    a, b = get('game-008.bmp'), get('game-009.bmp')
    # the pixels must start right behind the 64 colors, some viewers ignore the address in the header
    if len(a) != 310 + 61440 or a[10:14] != struct.pack('<I', 310): return False, f'NO GOOD FILE, {len(a)} bytes'
    with open(f'{opt.out}/{tag}_card.bmp', 'wb') as f: f.write(a)
    same = same_pixels(f'{opt.out}/{tag}.bmp', a)
    clean = subprocess.run(['fsck.vfat', '-n', img], capture_output=True).returncode == 0
    colors = len(set(a[310:]))
    # the full card: 30 KB are left
    img2 = new_card(tag + '_full', data)
    free = int(re.search(r'([\d ]+) bytes free', subprocess.run(['mdir', '-i', img2, '::'], capture_output=True, text=True).stdout)[1].replace(' ', ''))
    subprocess.run(['mcopy', '-i', img2, '-', '::fill'], input=bytes(free - 30000), check=True)
    text2 = simulate(tag + '_full', img2, menu_presses(t, SHOT) + ['--ms', f'{t + 3000:.0f}'])
    left = subprocess.run(['mdir', '-b', '-i', img2, '::screenshots'], capture_output=True, text=True).stdout
    full = 'Cannot write screenshot' in text2 and '.bmp' not in left.lower() and subprocess.run(['fsck.vfat', '-n', img2], capture_output=True).returncode == 0
    ok = same >= 224 * 256 * 0.995 and colors > 3 and a == b and clean and full and text.count('Saved screenshot') == 2
    return ok, (f'{same} of {224 * 256} pixels as on the screen, {colors} colors, second file ' + ('the same' if a == b else 'DIFFERENT') +
                ('' if clean else ', ERRORS ON THE CARD') + (', full card refused' if full else ', FULL CARD WRONG'))


def playback_test(tag, name):
    """"6) Record / playback": record a game with some buttons, save it, and play it twice. The work RAM must be the same in every picture,
    also with the first start after power-on"""
    path, data = rom_data(name)
    t, ITEM, img, ram = load_ms(data) + 600, 5, new_card(tag, data), f'{opt.out}/{tag}.ram'
    keys = menu_presses(t, ITEM) + press(t + 1900, 'a')                                             # "Record a new game", starts at about t + 2300
    keys += press(t + 4300, 'start', 83) + press(t + 4600, 'select', 47) + press(t + 4800, 'start', 61) + press(t + 5100, 'right+b', 333)
    keys += press(t + 5600, 'select+right', 80) + press(t + 6200, 'a') + press(t + 7100, 'a')       # stop, save, close the message
    keys += menu_presses(t + 7800, ITEM)[2:] + press(t + 9600, 'down', 50) + press(t + 10000, 'start')  # the menu is still open. Play it again and again
    text = simulate(tag, img, keys + ['--ms', f'{t + 18800:.0f}', '--ram-log', ram])
    d = open(ram, 'rb').read(); os.remove(ram)
    d = [d[i:i + 2048] for i in range(0, len(d) - 2047, 2048)]
    pictures = [int(x) for x in re.findall(r'Recording stopped: (\d+) of', text)]
    done = re.findall(r'Playback finished: (\d+) of (\d+) pictures in \d+ ms, (\d+) late', text)
    if len(pictures) != 1 or len(done) != 2 or any(a != b or c != '0' for a, b, c in done): return False, f'recorded {pictures}, played {done}'
    n = pictures[0] - 2
    starts = [i for i in range(1, len(d)) if not any(d[i]) and any(d[i - 1])] or [0]                # loadnes() clears the memory
    starts = [i for i in starts if len(d) - i >= n][-3:]
    first = d[starts[0]:starts[0] + n]
    same = [sum(a == b for a, b in zip(first, d[i:i + n])) for i in starts[1:]]
    return len(same) == 2 and all(x == n for x in same) and len(set(first)) > n // 2, f'recorded {n} pictures, the same when played: {same}'


def eeprom_test(tag, chip):
    """A test ROM writes to the EEPROM. The values must reach the save file and be there after a restart"""
    img, got = new_card(tag, make_rom(chip == '24C01')), []
    for i in (1, 2):
        simulate(f'{tag}_{i}', img, ['--ms', 12800])        # the firmware saves 10 s after the last write
        s = subprocess.run(['mtype', '-i', img, '::saves/game.srm'], capture_output=True).stdout
        got.append((s[0x10], s[0x11], s[0x20]) if len(s) > 0x20 else None)
    ok = got == [(0x5a, 0x5b, 0), (0x5a, 0x5b, 1)]
    return ok, 'bytes in the save file: ' + ' then '.join(' '.join(f'{x:02x}' for x in g) if g else 'none' for g in got)


def update_test(tag, case):
    """The updates in the Setup menu must write a good file, also after a write error, and refuse all others"""
    what, case = case.split(': ')
    with open(opt.firmware, 'rb') as f: old = f.read()
    if what == 'FPGA':
        folder, line, base = 'cores', 4, 0
        chip, tail = b'\x00\x00\x08\x1b', b'\x08\x00\x00\x00' + b'\xff' * 10
        if case == 'other board': chip = b'\x00\x01\x28\x1b'
        if case == 'cut file': tail = b''
        data = b'\xff' * 22 + b'\xa5\xc3\x06\x00\x00\x00' + chip + bytes(i * i >> 4 & 255 for i in range(9000)) + tail
    else:                       # the firmware under test, with 5000 bytes more, so that it is not the same
        folder, line, base = 'firmware', 5, FIRMWARE_ADDR
        data = old[:-32] + bytes(i * i >> 4 & 255 for i in range(5000)) + b'NESTANGF' + b'TEST'.ljust(16, b'\0')
        data += struct.pack('<I', len(data) + 8)
        data += struct.pack('<I', zlib.crc32(data))
        if case == 'cut file': data = data[:-3000]
        if case == 'damaged': data = data[:50000] + bytes([data[50000] ^ 1]) + data[50001:]
    img, flash = new_card(tag, b''), f'{opt.out}/{tag}.flash'
    with open(flash, 'wb') as f: f.write(data)
    subprocess.run(['mmd', '-i', img, '::' + folder], check=True)
    subprocess.run(['mcopy', '-i', img, flash, f'::{folder}/new.bin'], check=True)
    time_ms = 300 + len(data) / 1024 * 22           # to write and compare
    check = 0 if what == 'FPGA' else 1500           # to read the file
    keys = [(900, 'down'), (1100, 'a')] + [(2200 + 200 * i, 'down') for i in range(line)] + [(3200, 'a'), (4100, 'down'), (4300, 'a')]
    end = 5200 + check
    if case in ('good', 'write error'): keys.append((end, 'y')); end += check + time_ms       # NES B
    if case == 'write error': keys.append((end + 300, 'y')); end += 300 + time_ms             # try again
    text = simulate(tag, img, [x for t, b in keys for x in ('--press', f'{t:.0f}:{b}:50')] + ['--ms', f'{end + 300:.0f}', '--flash-save', flash] +
                    (['--flash-fault', hex(base + 0x1234)] if case == 'write error' else []), start=())
    with open(flash, 'rb') as f: got = f.read()
    os.remove(flash)
    good = case in ('good', 'write error')
    want = bytearray(b'\xff' * len(got))            # the whole flash
    want[FIRMWARE_ADDR:FIRMWARE_ADDR + len(old)] = old
    if good: want[base:base + len(data)] = data
    ok = got == want and text.count('Update complete') == good and text.count('Update failed') == (case == 'write error')
    if ok and good and what == 'firmware':          # does it start?
        new = f'{opt.out}/{tag}.bin'
        with open(new, 'wb') as f: f.write(got[FIRMWARE_ADDR:FIRMWARE_ADDR + 0x40000])
        ok = 'CORE_ID=1' in simulate(tag + '_2', img, ['--ms', 600], start=(), firmware=new)
        os.remove(new)
        return ok, 'the firmware is in the flash and starts' if ok else 'DOES NOT START'
    return ok, 'WRONG' if not ok else 'the design is in the flash' if good else 'refused, flash not touched'


# ---- run them

def run(test):
    kind, name = test
    funcs = {'pad': pad_test, 'slots': slots_test, 'game': game_test, 'freeze': freeze_test, 'menu': menu_test, 'shot': shot_test, 'playback': playback_test, 'eeprom': eeprom_test, 'update': update_test}
    tag = kind + '_' + re.sub(r'\W+', '_', os.path.splitext(os.path.basename(name))[0] if kind not in ('eeprom', 'update', 'slots') else name)[:40].strip('_')
    t0 = time.time()
    try: ok, info = funcs[kind](tag, name)
    except FileNotFoundError as e:
        if str(e) != NOT_FOUND: raise
        ok, info = None, NOT_FOUND
    except Exception as e: ok, info = False, f'{type(e).__name__}: {e}'
    if not opt.keep:
        for f in glob.glob(f'{opt.out}/{tag}*.img'): os.remove(f)
    return kind, name, ok, info, time.time() - t0


def main():
    global opt
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('games', nargs='*', help='file, or number such as 016a of a game in test_roms/')
    p.add_argument('--full', action='store_true')
    p.add_argument('--shots', help='screenshot times in ms after loading')
    p.add_argument('-j', type=int, default=max(1, (os.cpu_count() or 2) - 4), help='simulators at once (default %(default)s)')
    p.add_argument('--roms', default=os.environ.get('NESTANG_CLAUDE', ROOT) + '/nesroms', help='second place to look for games (default %(default)s)')
    p.add_argument('--firmware', default=ROOT + '/firmware/firmware.bin')
    p.add_argument('--sim', help='simulator to use, instead of building the current source')
    p.add_argument('--out', default=HERE + '/out', help='logs and pictures (default %(default)s)')
    p.add_argument('--timeout', type=int, default=3000, help='seconds for one simulator')
    p.add_argument('--keep', action='store_true', help='keep the SD card images')
    opt = p.parse_args()
    for a in ('out', 'firmware', 'sim'):
        if getattr(opt, a): setattr(opt, a, os.path.abspath(getattr(opt, a)))
    for tool in ('mformat', 'mcopy', 'mtype', 'fsck.vfat'):
        if not shutil.which(tool): sys.exit(f'{tool} is missing (packages mtools and dosfstools)')
    if not os.path.exists(opt.firmware): sys.exit('No firmware: ' + opt.firmware)
    os.makedirs(opt.out, exist_ok=True)
    if not opt.sim:
        print('Building the simulator...', flush=True)
        r = subprocess.run(['make', '-C', os.path.dirname(HERE), 'build'], capture_output=True, text=True)
        if r.returncode: sys.exit(r.stdout[-3000:] + r.stderr[-3000:])
        opt.sim = opt.out + '/simulator'                    # a copy, so that a new build does not disturb running tests
        shutil.copy2(os.path.dirname(HERE) + '/obj_dir/Vnestang_top', opt.sim + '.new')
        os.replace(opt.sim + '.new', opt.sim)

    if opt.games: tests = [('game', g) for g in opt.games]
    else:
        tests = [('slots', 'save'), ('slots', 'overwrite'), ('slots', 'full'), ('slots', 'fceux'), ('slots', 'own'), ('menu', SMB3), ('shot', SMB), ('game', SMB3), ('game', CV3), ('game', CRISIS), ('freeze', SMB), ('pad', SMB), ('playback', SMB)]
        tests += [('update', c) for c in ('FPGA: good', 'FPGA: write error', 'FPGA: cut file', 'FPGA: other board', 'firmware: good',
                                          'firmware: write error', 'firmware: cut file', 'firmware: damaged')]
        if opt.full:
            tests = [('eeprom', '24C01'), ('eeprom', '24C02')] + tests
            tests += [('game', f) for f in sorted(glob.glob(ROOT + '/test_roms/*/*.nes'), key=os.path.getsize, reverse=True)
                      if not os.path.basename(f).startswith(CRISIS)]
    print(f'{len(tests)} tests, {opt.j} at once. Logs and pictures: {opt.out}', flush=True)
    results = []
    with ThreadPoolExecutor(opt.j) as ex:
        for f in as_completed([ex.submit(run, t) for t in tests]):
            kind, name, ok, info, sec = r = f.result()
            results.append(r)
            word = {True: 'ok     ', False: 'FAILED ', None: 'SKIPPED'}[ok]
            print(f'{word} {kind:6} {os.path.basename(name)[:44]:44} {info} ({sec:.0f} s)', flush=True)
    n = {k: sum(r[2] is k for r in results) for k in (True, False, None)}
    print(f'\n{n[True]} ok, {n[False]} failed, {n[None]} skipped')
    if n[None]: print('Skipped tests did NOT run, because their game was not found.')
    sys.exit(1 if n[False] or n[None] else 0)


if __name__ == '__main__': main()
