#!/usr/bin/env python3
"""Automatic tests on the real board, over the USB cable. Close PuTTY first. Only "states" and "load" use /saves on the card.

  board_tests.py games OUT [/games ...]      start every game of these folders on the card, press the same buttons, and keep two
                                             pictures and the work RAM of each in OUT. About 15 s per game
  board_tests.py compare OLD NEW             compare two such folders, for example from the last and the new FPGA build.
                                             A few bytes and about 1% of a picture differ between two runs of the same build
  board_tests.py states OUT [/games ...]     save a state with the menu, play on, load it, and compare the pictures that follow by the
                                             checksum of the work RAM. Also keeps the state in OUT. Games that have a file in /saves are
                                             left out, and the new files in /saves are deleted afterwards. About 45 s per game
  board_tests.py load DIR [/games ...]       load the states DIR/GAME.ss1 with the menu, and keep the checksums of the work RAM of the next
                                             200 pictures, the work RAM and a picture. For states that tools/fcs.py has converted, see
                                             verilator/tests/fcs_test.py. The files are deleted from /saves afterwards. About 25 s each
                                             With --fcs the files DIR/GAME.fc0 that FCEUX wrote, which the board converts itself
  board_tests.py roms OUT [--roms DIR]       copy the test ROMs to /test_timing if needed, run them, keep their pictures

Games and ROMs that have their pictures in OUT already are left out, so an interrupted run can go on. compare needs Pillow.
"""
import argparse, glob, os, re, subprocess, sys, time
HERE = os.path.dirname(os.path.abspath(__file__)); ROOT = os.path.dirname(HERE)
ROM_LIST = HERE + '/../verilator/nes_bench/test_roms.txt'
# 200 frames for the title, then Start three times, walk and jump
FIRST, SECOND = ['200'], ['start:6', '50', 'start:6', '60', 'start:6', '60', 'right+a:60', 'right:60', 'b:10', 'right+a:40']


def board(*a, timeout=120):
    p = subprocess.run([sys.executable, '-B', HERE + '/nestang.py', *a], capture_output=True, text=True, timeout=timeout)
    if p.returncode: raise RuntimeError((p.stdout + p.stderr).strip()[-200:])
    return p.stdout


def start(path, size, test=True):
    board('start', *['--test'] * test, path)
    time.sleep(1.5 + size / 1024 * 0.0061)      # until it is loaded


def listing(folder):
    found = (re.match(r'\s*([\d,]+)  (.*\.nes)$', l) for l in board('ls', folder).splitlines())
    return [(folder.rstrip('/') + '/' + m[2], int(m[1].replace(',', ''))) for m in found if m]


def each(items, out, test):
    failed = 0
    for i, item in enumerate(items):
        name = os.path.basename(item[0])[:-4]
        t, result = time.time(), 'ok'
        try: test(name, *item)
        except (RuntimeError, OSError, subprocess.TimeoutExpired) as e: failed += 1; result = f'ERROR {e}'
        print(f'{i + 1}/{len(items)} {name}  {result}  {time.time() - t:.0f} s', flush=True)
    return failed


def games(out, folders):
    def test(name, path, size):
        if os.path.exists(f'{out}/{name}_2.png'): return
        start(path, size)
        board('play', *FIRST, f'shot:{out}/{name}_1.png', *SECOND, f'ram:{out}/{name}.ram', f'shot:{out}/{name}_2.png')
    return each([g for f in folders for g in listing(f)], out, test)


def saved_files():
    return [m[1] for m in (re.match(r'\s*[\d,]+  (.*)$', l) for l in board('ls', '/saves').splitlines()) if m]


def game_of(f):
    """Game.ss1, Game.ss1.bmp, Game.fc1, Game.srm -> Game"""
    return re.sub(r'(\.ss\d\.bmp|\.[^.]*)$', '', f)


def menu(item):
    board('menu', 'select+right'); time.sleep(0.6)
    if 'Save state' not in board('text'): raise RuntimeError('the menu does not open')
    board('menu', *['down'] * item, 'a'); time.sleep(2.5)
    t = board('text')
    if 'state: slot' in t:              # take the slot that it proposes. Firmware builds up to 17 had one slot
        board('menu', 'a')
        for _ in range(20):             # until the menu closes, so that the game has not run far after a quick "Load state"
            time.sleep(0.2)
            try: t = board('text')
            except RuntimeError: continue       # the board does not answer while it writes to the card
            if 'state: slot' not in t or 'any button' in t.lower(): break
    if '(no menu' not in t: raise RuntimeError('message: ' + ' '.join(x.strip('| ') for x in t.splitlines() if x.strip()[:1] == '|'))


def clean_up(todo, before):
    """Delete the new files of these games in /saves. The loader does not delete the save of the running game, so that one can stay"""
    names = {os.path.basename(p)[:-4].lower() for p, _ in todo}; before = [f.lower() for f in before]; n = 0
    for f in saved_files():
        if f.lower() in before or game_of(f).lower() not in names: continue
        try: board('rm', '--yes', '/saves/' + f); n += 1
        except RuntimeError as e: print(f'left on the card: /saves/{f}: {e}')
    print(f'{n} new files deleted from /saves')


def load(out, folders):
    kind = 'fc0' if opt.fcs else 'ss1'      # the state as FCEUX wrote it, converted by the board, or by tools/fcs.py
    before = [f.lower() for f in saved_files()]
    def test(name, path, size):
        if name.lower() in [game_of(f) for f in before]: raise RuntimeError('left out, it has files in /saves')
        if os.path.exists(f'{out}/{name}.png'): return
        board('put', f'{out}/{name}.{kind}', '--to', '/saves')
        try:
            start(path, size, False)
            board('play', '60')
            menu(3)
            board('play', f'crc:{out}/{name}.crc', '200', f'ram:{out}/{name}.ram', f'shot:{out}/{name}.png')
        finally:
            board('rm', '--yes', f'/saves/{name}.{kind}')
    todo = [g for f in folders for g in listing(f) if os.path.exists(f'{out}/{os.path.basename(g[0])[:-4]}.{kind}')
            and (not opt.only or re.search(opt.only, os.path.basename(g[0])))]
    try: return each(todo, out, test)
    finally: clean_up(todo, before)


def states(out, folders):
    """In OUT for each game: NAME.ss1 a state, NAME_0.crc what follows after it, _1.crc after "Save state", _2.crc after "Load state" """
    before, results = saved_files(), []
    base = lambda f: game_of(f).lower()
    def test(name, path, size):
        if name.lower() in map(base, before): raise RuntimeError('left out, it has files in /saves')
        if os.path.exists(f'{out}/{name}_0.png' if opt.after else f'{out}/{name}_2.crc'): return
        start(path, size, False)
        board('play', *FIRST, *SECOND, '30', f'state:{out}/{name}.ss1', f'crc:{out}/{name}_0.crc', '5', f'ram:{out}/{name}_5.ram', '55',
              f'ram:{out}/{name}_60.ram', '60', 'right+a:60', '60', f'ram:{out}/{name}_240.ram', f'shot:{out}/{name}_0.png')
        if opt.after: return
        menu(2)
        board('play', f'crc:{out}/{name}_1.crc', '200', f'shot:{out}/{name}_1.png')
        board('play', 'right:60', 'a:20', 'start:6', '60')
        menu(3)
        board('play', f'crc:{out}/{name}_2.crc.tmp', '200', f'shot:{out}/{name}_2.png')
        a, b = ([l.split()[1] for l in open(f'{out}/{name}_{k}')] for k in ('1.crc', '2.crc.tmp'))
        # both began a few pictures after the state
        good, of, shift = max((sum(x == y for x, y in zip(a[max(0, d):], b[max(0, -d):])), len(a) - abs(d), d) for d in range(-100, 101))
        os.replace(f'{out}/{name}_2.crc.tmp', f'{out}/{name}_2.crc')
        os.makedirs(out + '/slot1', exist_ok=True)      # what the menu wrote, for fcs_c_test.py --board
        for ending in 'ss1', 'fc1':
            if f'{name}.{ending}'.lower() in [f.lower() for f in saved_files()]: board('get', f'/saves/{name}.{ending}', '--to', out + '/slot1', '--force')
        results.append((name, good, of, len(set(a))))
        print(f'    {good} of {of} pictures the same, shifted by {shift}, {len(set(a))} different', flush=True)
        if good < of * 0.9: raise RuntimeError('NOT THE SAME')
    todo = [g for f in folders for g in listing(f) if not opt.only or re.search(opt.only, os.path.basename(g[0]))]
    try: return each(todo, out, test)
    finally: clean_up(todo, before)


def roms(out, folder):
    files = {os.path.basename(f)[:-4]: f for f in glob.glob(os.path.expanduser(folder) + '/**/*.nes', recursive=True)}
    wanted = [l.rstrip('\n').split(' ', 1) for l in open(ROM_LIST) if l[0] != '#']
    for _, name in wanted:
        if name not in files: print('MISSING', name)
    try: have = {os.path.basename(p) for p, _ in listing('/test_timing')}
    except RuntimeError: have = set()
    def test(name, path, frames):
        if os.path.exists(f'{out}/{name}.png'): return
        if name + '.nes' not in have: board('put', path, '--to', '/test_timing')
        start(f'/test_timing/{name}.nes', os.path.getsize(path))
        if name == 'nestest':                   # official instructions, then the others
            board('play', '120', 'start:10', '300', f'shot:{out}/nestest_1.png', 'select:10', '90', 'start:10', '300')
        elif name == 'AccuracyCoin': board('play', '120', 'start:10'); time.sleep(100)
        else: time.sleep(frames / 60 + 2)
        board('shot', f'{out}/{name}.png')
    return each([(files[name], int(n)) for n, name in wanted if name in files], out, test)


def compare(old, new):
    from PIL import Image
    for f in sorted(glob.glob(glob.escape(new) + '/*.ram')):
        name = os.path.basename(f)[:-4]
        if not os.path.exists(f'{old}/{name}.ram'): print(f'{name[:44]:44} not in {old}'); continue
        with open(f, 'rb') as a, open(f'{old}/{name}.ram', 'rb') as b: text = f'RAM {sum(x != y for x, y in zip(a.read(), b.read())):4} bytes'
        for k in '12':
            a, b = (Image.open(f'{d}/{name}_{k}.png').convert('RGB').getdata() for d in (old, new))
            text += f'   picture {k} {100 * sum(x != y for x, y in zip(a, b)) / len(a):5.1f}%, {len(set(b))} colors'
        print(f'{name[:44]:44} {text}')


ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
s = ap.add_subparsers(dest='cmd', required=True)
c = s.add_parser('games'); c.add_argument('out'); c.add_argument('folders', nargs='*', default=['/games'])
c = s.add_parser('states'); c.add_argument('out'); c.add_argument('folders', nargs='*', default=['/games'])
c.add_argument('--only', help='only games whose name matches this regular expression')
c.add_argument('--after', action='store_true', help='only the state and what follows, without the menu. For verilator/tests/fcs_test.py')
c = s.add_parser('load'); c.add_argument('out', metavar='DIR'); c.add_argument('folders', nargs='*', default=['/games']); c.add_argument('--only')
c.add_argument('--fcs', action='store_true', help='load: put the .fc0 files of FCEUX on the card, so that the board converts them')
c = s.add_parser('compare'); c.add_argument('old'); c.add_argument('new')
c = s.add_parser('roms'); c.add_argument('out'); c.add_argument('--roms', default=os.environ.get('NESTANG_CLAUDE', ROOT) + '/nes_test_roms/selected')
opt = ap.parse_args()
if opt.cmd == 'compare': sys.exit(compare(opt.old, opt.new))
os.makedirs(opt.out, exist_ok=True)
sys.exit(1 if (roms(opt.out, opt.roms) if opt.cmd == 'roms' else {'games': games, 'states': states, 'load': load}[opt.cmd](opt.out, opt.folders)) else 0)
