#!/usr/bin/env python3
"""Makes and shows .btn files: button presses that the board plays back, see "Record and play button presses" in the handbook.

  playback.py make GAME.nes BUTTONS OUT.btn     BUTTONS: 1 byte for each picture from power-on, bits 0-7 = A B Select Start Up Down Left Right
  playback.py make GAME.nes BUTTONS OUT.btn --player2 BUTTONS2
  playback.py info FILE.btn [GAME.nes]          length, size, and whether it is for this game
  playback.py raw FILE.btn OUT                  back to 1 byte for each picture

The first byte is for the time from power-on to the first vertical blank. The file format is described in firmware/playback.c.
"""
import argparse, itertools, os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from fcs import nes_sum

MAGIC, HEADER, MAX = b'NESTBTN1', 32, 128 * 1024

def rom_sum(path):
    d = open(path, 'rb').read()
    if d[:4] != b'NES\x1a': sys.exit(f'{path}: not a .nes file')
    return nes_sum(struct.unpack(f'<{len(d) // 4}I', d[:len(d) & ~3]))

def pack(rom, tracks):
    n = max(map(len, tracks)); tracks = [t.ljust(n, b'\0') for t in tracks]; out = bytearray()
    for b, g in itertools.groupby(zip(*tracks)):
        k = sum(1 for _ in g)
        while k: m = min(k, 256); out += bytes(b) + bytes([m & 255]); k -= m
    if not n or len(out) > MAX: sys.exit('empty, or too long for the firmware')
    return MAGIC + struct.pack('<IIBB14x', rom, n, len(tracks), 0) + out

def unpack(d):
    if d[:8] != MAGIC or len(d) <= HEADER: sys.exit('not a playback file')
    rom, n, players, start = struct.unpack_from('<IIBB', d, 8); w = players + 1; steps = d[HEADER:]
    if players not in (1, 2) or start or len(steps) % w: sys.exit('damaged, or made by a newer version')
    tracks = [b''.join(bytes([steps[i + p]]) * (steps[i + players] or 256) for i in range(0, len(steps), w)) for p in range(players)]
    if len(tracks[0]) != n: sys.exit('damaged: the length does not fit')
    return rom, tracks

if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter); s = p.add_subparsers(dest='cmd', required=True)
    c = s.add_parser('make'); c.add_argument('game'); c.add_argument('buttons'); c.add_argument('out'); c.add_argument('--player2')
    c = s.add_parser('info'); c.add_argument('file'); c.add_argument('game', nargs='?')
    c = s.add_parser('raw'); c.add_argument('file'); c.add_argument('out')
    o = p.parse_args()
    if o.cmd == 'make':
        d = pack(rom_sum(o.game), [open(f, 'rb').read() for f in (o.buttons, o.player2) if f]); assert unpack(d)[0] == rom_sum(o.game)
        with open(o.out, 'wb') as f: f.write(d)
        o.file, o.cmd = o.out, 'info'
    if o.cmd == 'info':
        d = open(o.file, 'rb').read(); rom, t = unpack(d); n = len(t[0]); sec = n / 60.0988
        print(f'{o.file}: {n:,} pictures, {int(sec // 60)}:{int(sec % 60):02}, {len(t)} controller{"s" * (len(t) > 1)}, {len(d):,} bytes')
        if o.game: print('It is for this game' if rom == rom_sum(o.game) else 'It is NOT for this game')
    if o.cmd == 'raw': open(o.out, 'wb').write(b''.join(bytes(x) for x in zip(*unpack(open(o.file, 'rb').read())[1])))
