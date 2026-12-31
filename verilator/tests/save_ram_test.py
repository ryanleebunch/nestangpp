#!/usr/bin/env python3
"""Can games write to their own save memory ($6000-$7FFF)? Compares the NES core with FCEUX.

  save_ram_test.py [GAME.nes ...]    without names: all games with a battery in test_roms/ and nesroms/ (--roms)
  save_ram_test.py --only-find       only step 1

1. FCEUX plays each game with many random button sequences. The one after which the most bytes of the save memory were written is
   kept in OUT/GAME.plan, and used again the next time.
2. The core plays the same in nes_bench, which notes each write that the mapper refuses.
3. FAILED: FCEUX has stored bytes that the core refused, as in StarTropics with its old header (MMC6 taken for an MMC3).
   "not reached": FCEUX stored something, but the game did not get there on the core, because it goes another way. Look at the picture.
   "nothing": no sequence made the game write anything in FCEUX. The search keeps the save memory from one sequence to the next, so
   "written" can be more than "stored", which comes from a fresh start.
Not tested here: mapper 5 (no battery saves) and mapper 16 (EEPROM). Needs FCEUX and Verilator. About 5 minutes per game and core.
"""
import argparse, concurrent.futures, glob, hashlib, json, os, random, re, shutil, subprocess, sys, tempfile, time
HERE = os.path.dirname(os.path.abspath(__file__)); ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE); sys.dont_write_bytecode = True
import fcs_test, fcs

BUTTONS = ['A', 'B', 'select', 'start', 'up', 'down', 'left', 'right']
WEIGHTS = [40, 4, 8, 28, 3, 9, 3, 5]
FIND = '''
emu.speedmode("maximum")
local plans = dofile("%s/plans.lua")
local seen, n = {}, 0
memory.registerwrite(0x6000, 0x2000, function(a, s, v) if v ~= 0 and not seen[a] then seen[a] = true; n = n + 1 end end)
local out = io.open("%s/found", "w")
for k, plan in ipairs(plans) do
  emu.poweron(); seen = {}; n = 0
  local p, last, at = 1, 0, 0
  for f = 1, %d do
    while plan[p] and f >= plan[p][1] + plan[p][3] do p = p + 1 end
    local j = {}
    if plan[p] and f >= plan[p][1] then j[plan[p][2]] = true end
    joypad.set(1, j); emu.frameadvance()
    if n > last then last = n; at = f end
  end
  out:write(string.format("%%d %%d %%d\\n", k, n, at)); out:flush()
end
out:close(); local h = io.open("%s/done", "w"); h:close(); os.exit(0)
'''


def sequence(seed, frames):
    r = random.Random(seed); f, plan = r.choice((40, 90, 180)), []
    while f < frames - 60:
        plan.append([f, r.choices(BUTTONS, WEIGHTS)[0], 6]); f += r.choice((20, 30, 45, 60, 90))
    return plan


def find(rom, name):
    """The sequence that writes the most, up to the last picture in which something new was written"""
    path = f'{opt.out}/{name}.plan'
    if os.path.exists(path): return json.load(open(path))
    plans = [sequence(k, opt.frames) for k in range(opt.tries)]
    with tempfile.TemporaryDirectory() as tmp:
        os.makedirs(tmp + '/.fceux')
        with open(tmp + '/.fceux/fceux.cfg', 'w') as f: f.write('SDL.VideoDriver = 2\n')
        with open(tmp + '/plans.lua', 'w') as f: f.write('return {' + ',\n'.join('{' + ','.join(f'{{{a},"{b}",{c}}}' for a, b, c in p) + '}' for p in plans) + '}')
        with open(tmp + '/run.lua', 'w') as f: f.write(FIND % (tmp, tmp, opt.frames, tmp))
        shutil.copy(rom, tmp + '/game.nes')
        env = dict(os.environ, HOME=tmp, QT_QPA_PLATFORM='offscreen', SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
        for v in ('DISPLAY', 'WAYLAND_DISPLAY'): env.pop(v, None)
        rows = []
        for attempt in range(3):
            try: subprocess.run(['fceux', '--sound', '0', '--loadlua', tmp + '/run.lua', tmp + '/game.nes'], env=env, timeout=240, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            except subprocess.TimeoutExpired: pass
            if os.path.exists(tmp + '/found'): rows = [tuple(map(int, l.split())) for l in open(tmp + '/found') if len(l.split()) == 3]
            if len(rows) >= min(8, opt.tries): break
        if not rows: raise RuntimeError('FCEUX did not finish')
    most = max(n for _, n, _ in rows)
    k, n, at = min((r for r in rows if r[1] >= most * 0.9), key=lambda r: r[2])       # nearly the most, and early
    result = {'bytes': n, 'frames': min(opt.frames, at + 90), 'plan': plans[k - 1], 'tried': len(rows)}
    with open(path, 'w') as f: json.dump(result, f)
    return result


def save_memory(state):         # what FCEUX has stored
    size, _, packed = fcs.struct.unpack('<III', state[4:16]); d = state[16:] if packed == 0xffffffff else fcs.zlib.decompress(state[16:]); pos = 0
    best = b''
    while pos + 5 <= len(d):
        n = fcs.struct.unpack('<I', d[pos + 1:pos + 5])[0]; p, end = pos + 5, pos + 5 + n
        while d[pos] == 16 and p + 8 <= end:
            name, l = d[p:p + 4].rstrip(b'\0').decode('latin1'), fcs.struct.unpack('<I', d[p + 4:p + 8])[0]
            if name in ('WRAM', 'WRAS') and l > len(best): best = d[p + 8:p + 8 + l]
            p += 8 + l
        pos = end
    return best


def test(item):
    rom, name = item; t = time.time()
    try:
        found = find(rom, name); base = f'{opt.out}/{name}'
        if not found['bytes']: return name, 'nothing', f'no writes in {found["tried"]} sequences', 0
        n = found['frames']; plan = [p for p in found['plan'] if p[0] < n]
        _, state, gd = fcs_test.fceux(rom, n, [(a, a + c, b) for a, b, c in plan], save=n, warm=0); ref = save_memory(state)
        press = [x for a, b, c in plan for x in ('--press', f'{a}:{1 << BUTTONS.index(b)}:{c}')]
        subprocess.run([opt.bench, rom, str(n), base, '--save-ram', *press], check=True, stdout=subprocess.DEVNULL, timeout=opt.timeout)
        saves = open(base + '.saves', 'rb').read(); ref8 = [any(ref[i::8192]) for i in range(8192)] if len(ref) >= 8192 else [any(ref[i % len(ref)::8192]) for i in range(8192)] if ref else [False] * 8192
        with open(rom, 'rb') as f: h = f.read(8)
        if h[6] >> 4 | h[7] & 0xf0 in (80, 82, 207): saves = saves[:0x1ef0] + bytes(16) + saves[0x1f00:]     # $7EF0-$7EFF are registers of the chip
        ok = sum(b & 1 for b in saves); refused = sum(b == 2 for b in saves); lost = sum(b == 2 and r for b, r in zip(saves, ref8)); stored = sum(ref8)
        info = f'FCEUX: written {found["bytes"]}, stored {stored}. Core: stored {ok}, refused {refused}, of these in FCEUX {lost}. {n} pictures'
        word = 'FAILED' if lost else 'nothing' if not stored else 'not reached' if ok < stored * 0.5 else 'ok'
        return name, word, info, time.time() - t
    except Exception as e: return name, 'ERROR', f'{type(e).__name__}: {e}', time.time() - t


def games():
    seen, out = set(), []
    for f in sorted(glob.glob(ROOT + '/test_roms/*/*.nes')) + sorted(glob.glob(os.path.expanduser(opt.roms) + '/*.nes')):
        with open(f, 'rb') as h: d = h.read()
        if d[:4] != b'NES\x1a' or not d[6] & 2: continue
        mapper = d[6] >> 4 | (0 if (d[7] & 12) != 8 and any(d[12:16]) else d[7] & 0xf0); k = hashlib.md5(d[16:]).digest()
        if k not in seen and mapper not in (5, 16): out.append(f)
        seen.add(k)
    return out


def main():
    global opt
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('games', nargs='*'); p.add_argument('--roms', default=os.environ.get('NESTANG_CLAUDE', ROOT) + '/nesroms'); p.add_argument('--out', default=HERE + '/out/saves')
    p.add_argument('-j', type=int, default=max(1, (os.cpu_count() or 2) - 4)); p.add_argument('--frames', type=int, default=1500); p.add_argument('--tries', type=int, default=40)
    p.add_argument('--bench', help='Vtop, instead of building it'); p.add_argument('--timeout', type=int, default=3000); p.add_argument('--only-find', action='store_true')
    opt = p.parse_args(); os.makedirs(opt.out, exist_ok=True)
    if not opt.bench:
        subprocess.run(['bash', ROOT + '/verilator/nes_bench/build.sh', opt.out + '/bench', ROOT + '/src', '--all-mappers'], check=True); opt.bench = opt.out + '/bench/Vtop'
    todo = [(f, re.sub(r'[^\w]+', '_', os.path.basename(f)[:-4]).strip('_')) for f in opt.games or games()]
    print(f'{len(todo)} games, {opt.j} at once', flush=True); count = {}
    with concurrent.futures.ThreadPoolExecutor(opt.j) as ex:
        if opt.only_find:
            for f in concurrent.futures.as_completed({ex.submit(find, *x): x for x in todo}): pass
            for r, n in todo: x = json.load(open(f'{opt.out}/{n}.plan')) if os.path.exists(f'{opt.out}/{n}.plan') else {}; print(n[:50], x.get('bytes'), x.get('frames'), x.get('tried'))
            return
        for f in concurrent.futures.as_completed([ex.submit(test, x) for x in todo]):
            name, word, info, sec = f.result(); count[word] = count.get(word, 0) + 1; print(f'{word:12}{name[:48]:50}{info} ({sec:.0f} s)', flush=True)
    print(count); sys.exit(bool(count.get('FAILED') or count.get('ERROR')))


if __name__ == '__main__': main()
