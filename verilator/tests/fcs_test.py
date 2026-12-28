#!/usr/bin/env python3
"""Test tools/fcs.py: does FCEUX continue from the save states of the board as the board does? Needs no board. See README.md

  tools/board_tests.py states DIR /games         # first: states of all games, and the checksum of the work RAM of every picture after them
  ./fcs_test.py DIR [--only REGEX]               # convert them, load them in FCEUX, press the same buttons, and compare the checksums.
                                                 # With "states DIR /games --after" it also compares the RAM byte by byte
  ./fcs_test.py --both-ways [--only REGEX]       # play in FCEUX, save, convert to NESTang and back, and compare how FCEUX continues
  ./fcs_test.py --write DIR [--only REGEX]       # states made by FCEUX, converted for the board, and how FCEUX continued. Then
  tools/board_tests.py load DIR                  # load them on the board, and
  ./fcs_test.py --loaded DIR                     # compare
  ./fcs_test.py --tables                         # random values in the registers of every mapper, there and back. Needs no games

Many games count or mix random numbers while they wait for the next picture. There a single CPU cycle changes the RAM, and later
perhaps the enemies. --both-ways measures that too: it moves the state of FCEUX by 1 to 3 cycles, without any conversion.
"""
import argparse, concurrent.futures, contextlib, glob, io, os, re, shutil, struct, subprocess, sys, tempfile, zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, ROOT + '/tools')
import fcs

LUA = '''
local n, plan, load, save, warm = %d, {%s}, %s, %d, %d
emu.speedmode("maximum")
local function press(i)
  local j = {}
  for _, p in ipairs(plan) do if i >= p[1] and i < p[2] then j[p[3]] = true end end
  joypad.set(1, j)
end
for i = 1, warm do if not load then press(i - warm) end emu.frameadvance() end
if load then savestate.load(savestate.object(1)) end
local h = io.open("%s/ram", "wb")
for i = 1, n do
  if i == save then local s = savestate.object(2); savestate.save(s); savestate.persist(s); s = nil; collectgarbage() end
  press(i); emu.frameadvance(); h:write(memory.readbyterange(0, 0x800))
end
h:close()
h = io.open("%s/last.gd", "wb"); h:write(gui.gdscreenshot()); h:close()
os.exit(0)
'''


def fceux(rom, frames, plan, state=None, save=0, warm=5):
    """Run it and return (the work RAM after each picture, the state saved before picture `save`, the last picture).
    plan: (first picture, picture after the last, button). Pictures before 1 are those of the warm-up"""
    with tempfile.TemporaryDirectory() as tmp:
        os.makedirs(tmp + '/.fceux/fcs')
        with open(tmp + '/.fceux/fceux.cfg', 'w') as f: f.write('SDL.VideoDriver = 2\n')
        with open(tmp + '/run.lua', 'w') as f:
            f.write(LUA % (frames, ','.join(f'{{{a},{b},"{n}"}}' for a, b, n in plan), 'true' if state else 'false', save, warm, tmp, tmp))
        shutil.copy(rom, tmp + '/game.nes')      # not a link: FCEUX would look for the states of the real name
        if state:
            with open(tmp + '/.fceux/fcs/game.fc1', 'wb') as f: f.write(state)
        env = dict(os.environ, HOME=tmp, QT_QPA_PLATFORM='offscreen', SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
        for v in ('DISPLAY', 'WAYLAND_DISPLAY'): env.pop(v, None)
        for attempt in range(4):            # it sometimes crashes without a window
            try: subprocess.run(['/usr/games/fceux', '--sound', '0', '--loadlua', tmp + '/run.lua', tmp + '/game.nes'], env=env, timeout=90,
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            except subprocess.TimeoutExpired: continue
            if os.path.exists(tmp + '/last.gd'): break
        else: raise RuntimeError('FCEUX did not finish')
        ram = open(tmp + '/ram', 'rb').read(); s = tmp + '/.fceux/fcs/game.fc2'
        return [ram[i:i + 2048] for i in range(0, len(ram), 2048)], open(s, 'rb').read() if save else None, open(tmp + '/last.gd', 'rb').read()


def convert(ss1, rom_path):
    rom = open(rom_path, 'rb').read()
    st = fcs.read_ss1(ss1, rom)
    if not fcs.ready(st['r']): raise RuntimeError('not at the start of an instruction in line 240')
    with tempfile.TemporaryDirectory() as tmp, contextlib.redirect_stdout(io.StringIO()):
        fcs.write_fcs(tmp + '/s', fcs.to_fcs(st, rom)); return open(tmp + '/s', 'rb').read()


def same(ref, new, near=6):
    """(first difference, how many are the same, of, shift, different values) for the best shift"""
    best = None
    for d in range(-near, near + 1):
        x, y = ref[max(0, d):], new[max(0, -d):]; n = min(len(x), len(y))
        eq = [p == q for p, q in zip(x, y)]; first = eq.index(False) if False in eq else n
        if best is None or (sum(eq), first) > (best[1], best[0]): best = first, sum(eq), n, d, len(set(ref))
    return best


def board_crc(path): return [int(l.split()[1], 16) for l in open(path)]


PRESS = [(121, 181, 'right'), (121, 181, 'A')]


def one(ss1):
    name = os.path.basename(ss1)[:-4]
    try:
        rom = glob.glob(f'{ROOT}/test_roms/*/{glob.escape(name)}.nes')[0]
        ref = board_crc(ss1[:-4] + '_0.crc'); state = convert(ss1, rom); best = None
        for d in range(-1, 4):              # the first picture of the list is one or a few after the state
            ram, _, gd = fceux(rom, len(ref) + 5, [(a + d, b + d, n) for a, b, n in PRESS], state)
            r = same(ref, [zlib.crc32(x) for x in ram]) + (d,)
            if best is None or (r[1], r[0]) > (best[1], best[0]): best = r; pic = gd
            if best[1] == best[2]: break
        ok = best[1] >= best[2] * 0.9
        if not ok and os.path.exists(ss1[:-4] + '_240.ram'):
            n, control = against_ram(ss1[:-4], rom, state)
            ok = all(x <= y * 1.5 + 20 for x, y in zip(n, control)); best = best[:5] + (f'{best[5]}   bytes {n}. Control: {control}',)
        return name, best + (ok,), pic
    except (Exception, SystemExit) as e: return name, f'{type(e).__name__}: {e}', None


def against_ram(base, rom, state):
    """The checksums differ. How many bytes of the RAM differ from the board, 5, 60 and 240 pictures after the state (states --after),
    and how many differ in FCEUX alone if its CPU is 1 to 3 cycles further"""
    board = [open(f'{base}_{n}.ram', 'rb').read() for n in (5, 60, 240)]
    bytes_off = lambda a, b: sum(x != y for x, y in zip(a, b))
    best = None
    for d in range(-1, 6):
        ram = fceux(rom, 256, [(a + d, b + d, n) for a, b, n in PRESS], state)[0]
        n = [min(bytes_off(b, x) for x in ram[at - 5:at + 12]) for b, at in zip(board, (5, 60, 240))]
        if best is None or sum(n) < sum(best): best = n
    ref = fceux(rom, 256, PRESS, state)[0]; control = [0] * 3
    for c in 1, 2, 3:
        ram = fceux(rom, 256, PRESS, moved(state, c))[0]
        control = [max(o, min(bytes_off(ref[at], x) for x in ram[at - 5:at + 6])) for o, at in zip(control, (5, 60, 240))]
    return best, control


PLAN = [(a, b, n) for a, l, names in ((200, 6, ['start']), (256, 6, ['start']), (322, 6, ['start']), (388, 60, ['right', 'A']), (448, 60, ['right']),
                                      (508, 10, ['A']), (518, 40, ['right', 'A'])) for b in [a + l] for n in names]
WARM = 590                                  # about the same moment as in board_tests.py


def native(rom, frames=240, save=1):
    """A state that FCEUX made while playing the game, and how it continued"""
    return fceux(rom, frames, [(a - WARM, b - WARM, n) for a, b, n in PLAN] + [(121, 181, 'right'), (121, 181, 'A')], save=save, warm=WARM)


def from_fceux(state, rom_path):
    with tempfile.TemporaryDirectory() as tmp:
        with open(tmp + '/s', 'wb') as f: f.write(state)
        rom = open(rom_path, 'rb').read(); st = fcs.to_ss1(fcs.read_fcs(tmp + '/s'), rom); fcs.write_ss1(tmp + '/t', st, rom)
        return open(tmp + '/t', 'rb').read()


def moved(state, cycles):
    """The same state of FCEUX, but the CPU is some cycles further"""
    with tempfile.TemporaryDirectory() as tmp:
        with open(tmp + '/s', 'wb') as f: f.write(state)
        chunks = {}
        for (kind, name), v in fcs.read_fcs(tmp + '/s').items():
            if name == 'ICou': v = struct.pack('<i', struct.unpack('<i', v)[0] + cycles * 48)
            chunks.setdefault(kind, []).append((name, v))
        fcs.write_fcs(tmp + '/s', list(chunks.items())); return open(tmp + '/s', 'rb').read()


# The largest values that the registers can have, where our module is made for several chips. And what a chip does not use
LIMITS = {11: dict(prg=3, chr=15), 38: dict(prg=3, chr=3), 66: dict(prg=3, chr=3), 86: dict(prg=3, chr=7), 101: dict(chr=15), 133: dict(prg=1, chr=3),
          140: dict(prg=3, chr=15), **{m: dict(scalar=112) for m in (21, 22, 23, 24, 25, 26)}}
UNUSED = {33: ('IRQC', 'IRQL', 'IRQA'), 88: ('MIRR',), 207: ('MIRR', 'WRME'), 153: ('REGS',)}


def tables():
    """What does not come back with the same value"""
    import random
    import fcs_mappers as M
    random.seed(1); bad = 0
    for m in sorted(M.CHIPS):
        lost, rounds = {}, 300
        for sub in (0, 1) if m == 4 else (0,):
            rom = bytes([78, 69, 83, 26, 16, 16, (m & 15) << 4, m & 0xf0 | 8, sub << 4, 0, 0, 0, 0, 0, 0, 0]) + bytes(16384 * 16 + 8192 * 16)
            fields = M.chip(rom, m).fields(m)
            for _ in range(rounds):
                r = {n: random.randint(0, LIMITS.get(m, {}).get(n[2:], (1 << w) - 1)) for n, w in fields}; r.update(v=random.getrandbits(15), obj_size=random.getrandbits(1))
                mem = lambda n: bytes(random.getrandbits(8) for _ in range(256)) * (n // 256) if n >= 256 else bytes(random.getrandbits(8) for _ in range(n))
                size = M.region(m, 0); st = {'cartram': mem(8192), 'region': mem(size), 'r': r}
                a = M.Cart(rom, m, r, st); out = {}
                for n, v in M.chip(rom, m).to_fcs(a): out.setdefault((16, n), v)
                out.setdefault((16, 'WRAM'), st['cartram'])
                r2 = dict.fromkeys(r, 0); r2.update(v=r['v'], obj_size=r['obj_size']); st2 = {'cartram': out[16, 'WRAM'][:8192], 'region': bytes(size), 'r': r2}
                b = M.Cart(rom, m, r2, st2, out); b.irq = a.irq; M.chip(rom, m).to_ss1(b)
                again = {}                  # what FCEUX gets the second time has to be the same as the first time
                for n, v in M.chip(rom, m).to_fcs(b): again.setdefault((16, n), v)
                for (_, n), v in out.items():
                    if (16, n) in again and n not in UNUSED.get(m, ()) and again[16, n] != v: lost[n] = lost.get(n, 0) + 1
                if a.irq != b.irq: lost['interrupt'] = lost.get('interrupt', 0) + 1
        bad += bool(lost); print(f'mapper {m:3} {"ok" if not lost else "NOT THE SAME of " + str(rounds) + ": " + str(lost)}')
    print(f'{len(M.CHIPS) - bad} mappers ok, {bad} not')


def both_ways(rom):
    name = os.path.basename(rom)[:-4]
    try:
        ref, state, pic = native(rom)
        with tempfile.TemporaryDirectory() as tmp, contextlib.redirect_stdout(io.StringIO()) as text:
            with open(tmp + '/t', 'wb') as f: f.write(from_fceux(state, rom))
            back = convert(tmp + '/t', rom)
        ram, _, new = fceux(rom, 240, [(121, 181, 'right'), (121, 181, 'A')], back)
        def differ(ram, new): return [sum(x != y for x, y in zip(ref[i], ram[i])) for i in (0, 4, 59, 239)] + [sum(pic[i:i + 4] != new[i:i + 4] for i in range(11, len(pic), 4))]
        n = differ(ram, new); control = [0] * 5
        if any(n):
            for c in 1, 2, 3:
                ram2, _, new2 = fceux(rom, 240, [(121, 181, 'right'), (121, 181, 'A')], moved(state, c))
                control = [max(x) for x in zip(control, differ(ram2, new2))]
        ok = all(x <= y * 1.5 + more for x, y, more in zip(n, control, (20, 20, 20, 20, 100)))
        return name, same([zlib.crc32(x) for x in ref], [zlib.crc32(x) for x in ram]) + (f'0   bytes {n[:4]}, {n[4]} pixels. Control: {control[:4]}, {control[4]}', ok), None
    except (Exception, SystemExit) as e: return name, f'{type(e).__name__}: {e}', None


def write(a):
    rom, out = a; name = os.path.basename(rom)[:-4]
    try:
        ram, state, _ = native(rom, 420)    # no buttons: nobody knows on the board how many pictures after the state they come
        ram = fceux(rom, 420, [], state)[0]
        with contextlib.redirect_stdout(io.StringIO()): ss1 = from_fceux(state, rom)
        for ending, d in ('.ss1', ss1), ('.fc0', state), ('.ref', zlib.compress(b''.join(ram))):
            with open(f'{out}/{name}{ending}', 'wb') as f: f.write(d)
        return f'{name}: written'
    except (Exception, SystemExit) as e: return f'{name}: ERROR {type(e).__name__}: {e}'


def loaded(crc):
    """How many bytes of the RAM on the board, 200 pictures after "Load state", differ from FCEUX. The control as in against_ram()"""
    base = crc[:-4]; name = os.path.basename(base)
    try:
        d = zlib.decompress(open(base + '.ref', 'rb').read()); ref = [d[i:i + 2048] for i in range(0, len(d), 2048)]
        crcs = [zlib.crc32(x) for x in ref]; on_board = board_crc(crc)
        equal = max(sum(x == y for x, y in zip(crcs[d:], on_board)) for d in range(len(crcs) - len(on_board) + 1))
        ram = open(base + '.ram', 'rb').read(); off = lambda a, b: sum(x != y for x, y in zip(a, b))
        diff = [off(ram, x) for x in ref]; n = min(diff); at = diff.index(n); control = 0
        if n:
            rom = glob.glob(f'{ROOT}/test_roms/*/{glob.escape(name)}.nes')[0]; state = open(base + '.fc0', 'rb').read()
            for c in 1, 2, 3:
                new = fceux(rom, len(ref), [], moved(state, c))[0]
                control = max(control, min(off(ref[at], x) for x in new[max(0, at - 5):at + 6]))
        return name, f'{equal:4} of {len(on_board)} the same RAM. After 200 pictures {n:4} bytes differ from picture {at + 1:3} of FCEUX. Control: {control}', n <= control * 1.5 + 20
    except Exception as e: return name, f'ERROR {type(e).__name__}: {e}', False


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('dir', nargs='?'); p.add_argument('--tables', action='store_true'); p.add_argument('--write', metavar='DIR'); p.add_argument('--loaded', metavar='DIR'); p.add_argument('--both-ways', action='store_true'); p.add_argument('--roms', default=ROOT + '/test_roms/1_with_save_states'); p.add_argument('--only', default=''); p.add_argument('-j', type=int, default=8)
    a = p.parse_args(); good = bad = 0
    files = [f for f in sorted(glob.glob(glob.escape(a.dir or '') + '/*.ss1')) if re.search(a.only, os.path.basename(f)) and os.path.exists(f[:-4] + '_0.crc')]
    if a.tables: return tables()
    if a.write:
        os.makedirs(a.write, exist_ok=True); roms = [f for f in sorted(glob.glob(glob.escape(a.roms) + '/*.nes')) if re.search(a.only, os.path.basename(f))]
        with concurrent.futures.ProcessPoolExecutor(a.j) as ex:
            for t in ex.map(write, [(r, a.write) for r in roms]): print(t)
        return
    if a.loaded:
        files = [f for f in sorted(glob.glob(glob.escape(a.loaded) + '/*.crc')) if re.search(a.only, os.path.basename(f))]
        with concurrent.futures.ProcessPoolExecutor(a.j) as ex:
            for name, text, ok in ex.map(loaded, files):
                good += ok; bad += not ok; print(f'{name[:38]:38} {text}{"" if ok else "   <--"}')
        print(f'{good} games continue in the same way, {bad} do not'); return
    if a.both_ways: files = [f for f in sorted(glob.glob(glob.escape(a.roms) + '/*.nes')) if re.search(a.only, os.path.basename(f))]
    elif not a.dir: p.error('DIR or --both-ways')
    print('                                       same RAM   first difference   different values   shift, buttons')
    with concurrent.futures.ProcessPoolExecutor(a.j) as ex:
        for name, r, pic in ex.map(both_ways if a.both_ways else one, files):
            if isinstance(r, str): print(f'{name[:38]:38} ERROR {r}', flush=True); bad += 1; continue
            print(f'{name[:38]:38} {r[1]:4} of {r[2]:4} {r[0] if r[0] < r[2] else "-":>12} {r[4]:16} {r[3]:12} {r[5]}', flush=True)
            if r[6]: good += 1
            else: bad += 1
    print(f'{good} games continue in the same way, {bad} do not')


if __name__ == '__main__': main()
