#!/usr/bin/env python3
"""Runs the test ROMs of test_roms.txt in the fast test bench, longest first, and compares the pictures with known good ones.

  test_roms.py obj/Vtop --good results/board

ROMs are looked up below --roms (nes_test_roms/selected in the project folder, or in $NESTANG_CLAUDE if that is set) by the names in test_roms.txt. Pictures to compare with are NAME.png, 256 x 240, for example from
tools/board_tests.py. Colors may differ, shapes may not. Needs Pillow. The longest ROM takes about 10 minutes.
"""
import argparse, concurrent.futures as cf, glob, os, subprocess
from PIL import Image
D = os.path.dirname(os.path.abspath(__file__)); ROOT = os.path.dirname(os.path.dirname(D))
ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
ap.add_argument('sim'); ap.add_argument('names', nargs='*', help='only ROMs with one of these words in the name')
ap.add_argument('--good', required=True); ap.add_argument('--roms', default=os.environ.get('NESTANG_CLAUDE', ROOT) + '/nes_test_roms/selected')
ap.add_argument('--out', default='out_test_roms'); ap.add_argument('-j', type=int, default=8, help='simulators at once')
opt = ap.parse_args(); os.makedirs(opt.out, exist_ok=True)
roms = {os.path.basename(f)[:-4]: f for f in glob.glob(os.path.expanduser(opt.roms) + '/**/*.nes', recursive=True)}
jobs = []
for l in open(D + '/test_roms.txt'):
    if l[0] == '#': continue
    n, name = l.rstrip('\n').split(' ', 1)
    if name == 'AccuracyCoin' or opt.names and not any(w in name for w in opt.names): continue   # it has its own script
    if name in roms: jobs.append((int(n), name))
    else: print('MISSING', name)

def run(job):
    n, name = job
    extra = ['--press', '60:8:5'] if name == 'nestest' else ['--blargg']
    subprocess.run([os.path.abspath(opt.sim), roms[name], str(n + (400 if name == 'nestest' else 60)), f'{opt.out}/{name}'] + extra, stdout=subprocess.DEVNULL)

with cf.ThreadPoolExecutor(opt.j) as e: list(e.map(run, sorted(jobs, reverse=True)))
bad = 0
for _, name in jobs:
    # board_tests.py runs both pages of nestest, this script only the first
    p = open(f'{opt.out}/{name}.pic', 'rb').read(); w = open(f'{opt.out}/{name}.wram', 'rb').read(4)
    q, m, note = Image.open(f'{os.path.expanduser(opt.good)}/{name}{"_1" if name == "nestest" else ""}.png').convert('RGB').getdata(), {}, ''
    for a, b in zip(p, q): m.setdefault(a, {}); m[a][b] = m[a].get(b, 0) + 1
    diff = sum(sum(v.values()) - max(v.values()) for v in m.values())
    if diff: note += f', {diff} dots differ'
    if w[1:] == b'\xde\xb0\x61' and w[0]: note += f', status {w[0]}'
    if note: bad += 1; print(name + note)
print(f'{len(jobs)} test ROMs, {bad} with a difference or a failure')
