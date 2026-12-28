#!/usr/bin/env python3
"""Reference pictures from the FCEUX emulator, to compare with the simulator and the board. See README.md

  ./fceux_ref.py --headers                        # which games in test_roms/ have a wrong header, as far as FCEUX knows
  ./fceux_ref.py 066b --press 9000:start --shot 5000,12000,20000
"""
import argparse, concurrent.futures, glob, os, re, struct, subprocess, sys, tempfile, zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
FPS = 60.0988
# the simulator's --press uses the names of an SNES controller
NAMES = {'b': 'A', 'y': 'B', 'select': 'select', 'start': 'start', 'up': 'up', 'down': 'down', 'left': 'left', 'right': 'right'}

LUA = '''
local plan, shots, last = {%s}, {%s}, %d
emu.speedmode("maximum")
for f = 0, last do
  local j = {}
  for _, p in ipairs(plan) do if f >= p[1] and f < p[2] then j[p[3]] = true end end
  joypad.set(1, j)
  if shots[f] then
    local h = io.open(string.format("%%s/%%d.gd", "%s", f), "wb"); h:write(gui.gdscreenshot()); h:close()
  end
  emu.frameadvance()
end
local h = io.open("%s/done", "w"); h:close()
os.exit(0)
'''


def frame(ms): return round(float(ms) * FPS / 1000)


def run_fceux(rom, presses, shots):
    """Return (what FCEUX printed, {frame: raw screenshot})"""
    with tempfile.TemporaryDirectory() as tmp:
        os.makedirs(tmp + '/.fceux')
        # 2: draw without OpenGL. Its own HOME, so the settings and saves of the user are not touched
        with open(tmp + '/.fceux/fceux.cfg', 'w') as f: f.write('SDL.VideoDriver = 2\n')
        plan = ','.join(f'{{{a},{b},"{n}"}}' for a, b, n in presses)
        with open(tmp + '/run.lua', 'w') as f:
            f.write(LUA % (plan, ','.join(f'[{s}]=true' for s in shots), max(shots + [60]), tmp, tmp))
        env = dict(os.environ, HOME=tmp, QT_QPA_PLATFORM='offscreen', SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy')
        for v in ('DISPLAY', 'WAYLAND_DISPLAY'): env.pop(v, None)
        for attempt in range(3):            # it sometimes crashes without a window
            r = subprocess.run([opt.fceux, '--sound', '0', '--loadlua', tmp + '/run.lua', rom], env=env, timeout=opt.timeout,
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            if os.path.exists(tmp + '/done'): break
        else: raise RuntimeError('FCEUX did not finish')
        return r.stdout.decode(errors='replace'), {s: open(f'{tmp}/{s}.gd', 'rb').read() for s in shots}


def save_png(name, gd):                     # a gd2 truecolor picture: 11 bytes of header, then ARGB
    w, h = struct.unpack('>HH', gd[2:6])
    px = gd[11:]
    rows = b''.join(b'\0' + b''.join(px[i + 1:i + 4] for i in range(y * w * 4, (y + 1) * w * 4, 4)) for y in range(h))
    chunk = lambda t, d: struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d))
    with open(name, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0)) +
                chunk(b'IDAT', zlib.compress(rows)) + chunk(b'IEND', b''))


def find(name):
    if os.path.isfile(name): return name
    m = glob.glob(f'{ROOT}/test_roms/*/{glob.escape(name)} *.nes')
    if not m: sys.exit(f'{name}: game not found')
    return m[0]


def header(rom):
    try: text = run_fceux(rom, [], [])[0]
    except Exception as e: return f'NOT CHECKED: {e}'
    m = re.search(r'information will be corrected in RAM\.\s*(.*)', text)
    return m.group(1).strip() if m else '' if 'Mapper #' in text else 'NOT CHECKED: FCEUX did not load it'


def main():
    global opt
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('games', nargs='*', help='file, or number such as 016a of a game in test_roms/')
    p.add_argument('--headers', action='store_true', help='only check the headers. Without games: all of test_roms/')
    p.add_argument('--press', action='append', default=[], metavar='T:BTNS[:D]', help="as in the simulator, but T counts from the start of the game")
    p.add_argument('--shot', default='2000,5000,10000,15000', help='times in ms (default %(default)s)')
    p.add_argument('--out', default=HERE + '/out', help='folder for the pictures (default %(default)s)')
    p.add_argument('--fceux', default='/usr/games/fceux')
    p.add_argument('--timeout', type=int, default=120)
    opt = p.parse_args()
    if opt.headers:
        roms = [find(g) for g in opt.games] or sorted(glob.glob(ROOT + '/test_roms/*/*.nes'))
        if not roms: sys.exit('no games found')
        with concurrent.futures.ThreadPoolExecutor(4) as pool: res = list(pool.map(header, roms))
        for r, t in zip(roms, res):
            if t: print(f'{os.path.basename(r)}: {t}')
        bad = sum(t.startswith('NOT CHECKED') for t in res)
        print(f'{len(roms)} games, {sum(map(bool, res)) - bad} with a wrong header, {bad} not checked')
        return 1 if any(res) else 0
    if not opt.games: p.error('name a game, or use --headers')
    presses = []
    for a in opt.press:
        t, b, d = (a.split(':') + ['100'])[:3]
        for n in b.split('+'):
            if n not in NAMES: sys.exit(f'{n}: not a button of an NES controller. NES A is b, NES B is y')
            presses.append((frame(t), frame(float(t) + float(d)), NAMES[n]))
    ms = {frame(t): t for t in opt.shot.split(',')}
    os.makedirs(opt.out, exist_ok=True)
    for g in opt.games:
        rom = find(g)
        tag = re.sub(r'\W+', '_', os.path.basename(rom)[:-4])
        for f, gd in run_fceux(rom, presses, sorted(ms))[1].items():
            save_png(f'{opt.out}/fceux_{tag}_{ms[f]}.png', gd)
            print(f'{opt.out}/fceux_{tag}_{ms[f]}.png')
    return 0


if __name__ == '__main__': sys.exit(main())
