#!/usr/bin/env python3
"""Convert save states between NESTang (.ss1) and the FCEUX emulator (.fc0 to .fc9).

  tools/fcs.py "Game.nes" "Game.ss1"             # makes Game.fc0
  tools/fcs.py "Game.nes" "Game.fc0"             # makes Game.ss1

FCEUX looks for its states in ~/.fceux/fcs/, NESTang in /saves on the card (tools/nestang.py put Game.ss1 --force).
"""
import argparse, os, shutil, struct, subprocess, sys, tempfile, zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from fcs_mappers import Cart, chip, region

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CHAIN_BITS = 751                        # without the mapper

# ---- the scan chain, from its input to its output, see src/savestate.sv
def _length(n): return [(n + 'halt', 1), (n + 'len', 8), (n + 'len_next', 8), (n + 'on_1', 1), (n + 'clear', 1), (n + 'on', 1)]
def _env(n): return [(n + 'env_div', 4), (n + 'env_reload', 1), (n + 'env_loop', 1), (n + 'env_off', 1), (n + 'vol', 4), (n + 'env', 4)]
def _square(n): return _length(n) + _env(n) + [(n + 'duty', 2), (n + 'sw_on', 1), (n + 'sw_neg', 1), (n + 'sw_reset', 1), (n + 'sw_period', 3),
                                               (n + 'sw_div', 3), (n + 'sw_shift', 3), (n + 'period', 11), (n + 'timer', 12), (n + 'seq', 3)]
FIELDS = [('pad1', 8), ('pad2', 8), ('pad_clock', 2), ('odd', 1),
    ('dma_dmc', 1), ('dma_spr', 2), ('dma_last', 8), ('dma_addr', 16),
    ('PC', 16), ('IR', 8), ('S', 8), ('bcd', 1), ('ops', 11), ('wrn', 1), ('nmi_cycle', 1), ('irq_cycle', 1), ('rdy_mod', 1),
    ('A', 8), ('X', 8), ('Y', 8), ('P', 8), ('BusA', 8), ('BusB', 8), ('BusB2', 8), ('AD', 8), ('BAL', 9), ('BAH', 8), ('DL', 8),
    ('nmi_entered', 1), ('mcycle', 3), ('rst_cycle', 1), ('nmi_act', 1), ('irq_req', 1), ('nmi_req', 1), ('nmi_n', 1), ('irq_n', 1),
    ('enabled', 5), ('enabled_1', 5)] + _square('q0_') + _square('q1_') + _length('t_') + [
    ('t_period', 11), ('t_applied', 11), ('t_timer', 11), ('t_seq', 5), ('t_lin_period', 7), ('t_lin_period_1', 7), ('t_lin', 7),
    ('t_ctrl', 1), ('t_reload', 1), ('t_latch', 4)] + _length('n_') + _env('n_') + [
    ('n_short', 1), ('n_shift', 15), ('n_period', 4), ('n_timer', 11), ('n_clock', 1),
    ('d_irq_on', 1), ('d_loop', 1), ('d_freq', 4), ('d_start', 8), ('d_length', 8), ('d_left', 12), ('d_buffer', 8), ('d_timer', 9),
    ('d_vol', 7), ('d_vol_next', 7), ('d_silence', 1), ('d_full', 1), ('d_shift', 8), ('d_bits', 3), ('d_on', 1), ('d_on_1', 1),
    ('d_on_2', 1), ('d_on_3', 1), ('d_addr', 15), ('d_irq', 1), ('d_clock', 1),
    ('f_irq', 1), ('f_irq_buf', 1), ('f_mode_2', 1), ('f_mode', 1), ('f_irq_off', 1), ('f_reset_2', 1), ('f_w1', 1), ('f_w2', 1), ('f_pos', 15),
    ('cycle', 9), ('vblank', 1), ('line', 9), ('prerender', 1), ('even', 1),
    ('incr', 1), ('v', 15), ('t', 15), ('x', 3), ('toggle', 1),
    ('oam_ptr', 8), ('spr_p', 3), ('spr_state', 2), ('oam_data', 8), ('spr0_curr', 1), ('overflow', 1), ('spr_overflow', 1), ('spr0', 1),
    ('rendering', 1), ('spr0_hit', 1), ('obj_patt', 1), ('bg_patt', 1), ('obj_size', 1), ('nmi_on', 1), ('gray', 1), ('bg_clip', 1),
    ('obj_clip', 1), ('bg_on', 1), ('obj_on', 1), ('emphasis', 3), ('nmi_flag', 1), ('vram_latch', 8), ('vram_delayed', 1), ('ppu_bus', 8),
    ('joy_out', 3), ('open_bus', 8)]
assert sum(w for _, w in FIELDS) == CHAIN_BITS

def mapper_of(rom):
    dirty = rom[7] & 0xc != 8 and (rom[9] & 0xfe or any(rom[10:16]))        # as nes_mapper() in firmware.c
    return rom[6] >> 4 | (0 if dirty else rom[7] & 0xf0)

def fields_of(rom):
    """The whole chain for this game. The registers of the mapper come last"""
    m = mapper_of(rom); c = chip(rom, m)
    if c is None: sys.exit(f'Mapper {m}: states cannot be converted. FCEUX does not know this mapper, or NESTang has no save states for it')
    return FIELDS + c.fields(m)

def decode(fields, words):
    v = int.from_bytes(struct.pack(f'<{len(words)}I', *words), 'little')
    r = {}
    for name, w in reversed(fields): r[name] = v & (1 << w) - 1; v >>= w
    return r

def encode(fields, r):
    v = 0
    for name, w in fields:
        if not 0 <= r[name] < 1 << w: sys.exit(f'{name} = {r[name]} does not fit')
        v = v << w | r[name]
    return struct.unpack('<64I', v.to_bytes(256, 'little'))

# ---- .ss1: struct nes_state in firmware/firmware.c
MEM = [('oam', 256), ('palette', 32), ('ram', 2048), ('vram', 2048), ('chr', 8192), ('cartram', 8192)]
def words(d): return struct.unpack(f'<{len(d) // 4}I', d)
def nes_sum(ws):
    s = 0
    for w in ws: s = s + w & 0xffffffff; s = (s << 5 & 0xffffffff | s >> 27) ^ 0x9e3779b9
    return s

def read_ss1(path, rom):
    d = open(path, 'rb').read(); m, fields = mapper_of(rom), fields_of(rom)
    if len(d) < 20932 or d[:4] != b'NESS': sys.exit(f'{path}: not a save state of NESTang')
    h, bits, extra = words(d[:32]), sum(w for _, w in fields), region(m, rom[6] & 8)
    if h[3] != nes_sum(words(rom[:len(rom) // 4 * 4])): sys.exit(f'{path}: the state belongs to another game file')
    size = 20932 + (132 + extra if extra or bits > 1024 else 0)
    if h[4] != m or h[5] != bits or len(d) != size: sys.exit(f'{path}: mapper {h[4]}, {h[5]} bits, {len(d)} bytes. Expected {m}, {bits}, {size}')
    for part in d[:20932], d[20932:]:
        if part and nes_sum(words(part[:-4])) != words(part[-4:])[0]: sys.exit(f'{path}: damaged (checksum)')
    st, pos = {'rom_sum': h[3], 'mapper': m}, 160
    st['r'] = decode(fields, (words(d[32:160]) + (words(d[20932:21060]) if len(d) > 20932 else ()))[:(bits + 31) // 32])
    for n, size in MEM: st[n] = d[pos:pos + size]; pos += size
    st['region'] = d[21060:-4] if extra else b''
    return st

def write_ss1(path, st, rom):
    fields = fields_of(rom); chain = struct.pack('<64I', *encode(fields, st['r'])); bits = sum(w for _, w in fields)
    end = chain[128:] + st['region'] if st['region'] or bits > 1024 else b''
    if end: end += struct.pack('<I', nes_sum(words(end)))
    d = struct.pack('<8I', 0x5353454e, 1, 20932 + len(end), st['rom_sum'], st['mapper'], bits, 0, 0) + chain[:128]
    d += b''.join(st[n] for n, _ in MEM)
    d += struct.pack('<I', nes_sum(words(d)))
    assert len(d) == 20932
    with open(path, 'wb') as f: f.write(d + end)

# ---- .fc0: chunks of named values
def read_fcs(path):
    d = open(path, 'rb').read()
    if d[:4] != b'FCSX': sys.exit(f'{path}: not a save state of FCEUX')
    size, _, packed = struct.unpack('<III', d[4:16])
    d = d[16:] if packed == 0xffffffff else zlib.decompress(d[16:16 + packed])
    r, pos = {}, 0
    while pos + 5 <= size:
        kind, n = d[pos], struct.unpack('<I', d[pos + 1:pos + 5])[0]
        pos += 5; end = pos + n
        while kind in (1, 2, 3, 4, 5, 16) and pos < end:
            name = d[pos:pos + 4].rstrip(b'\0').decode('latin1'); k = struct.unpack('<I', d[pos + 4:pos + 8])[0]
            r[kind, name] = d[pos + 8:pos + 8 + k]; pos += 8 + k
        pos = end
    return r

def write_fcs(path, chunks):
    d = b''
    for kind, values in chunks:
        c = b''.join(n.encode().ljust(4, b'\0') + struct.pack('<I', len(v)) + v for n, v in values)
        d += struct.pack('<BI', kind, len(c)) + c
    z = zlib.compress(d)
    with open(path, 'wb') as f: f.write(b'FCSX' + struct.pack('<III', len(d), 20604, len(z)) + z)

# ---- sound timers that count with shift registers
def lfsr(bits, tap):                    # {value: steps since the all-ones or start value}
    v, r = (1 << bits) - 1, []
    seen = set()
    while v not in seen: seen.add(v); r.append(v); v = (v << 1 & (1 << bits) - 1) | (v >> bits - 1 ^ v >> tap) & 1
    return r
FRAME = lfsr(15, 13); FRAME_AT = {v: i for i, v in enumerate(FRAME)}
FRAME_EVENTS = [FRAME_AT[v] for v in (0x1061, 0x3603, 0x2cd3, 0x0a1f, 0x7185)]  # quarters 1 to 4, and the end of the long sequence
DMC = lfsr(9, 4); DMC_AT = {v: i for i, v in enumerate(DMC)}; DMC_END = DMC_AT[0x100]
DMC_PITCH = [0x19D, 0x0A2, 0x185, 0x1B6, 0x0EF, 0x1F8, 0x17C, 0x117, 0x120, 0x076, 0x11E, 0x13E, 0x162, 0x123, 0x0E3, 0x0D5]
NOISE = [0x200, 0x280, 0x2A8, 0x6EA, 0x4E4, 0x674, 0x630, 0x730, 0x4AC, 0x304, 0x722, 0x230, 0x213, 0x782, 0x006, 0x014]

NMI_LATE = 11                           # dots. FCEUX starts the vertical blank this much later than a NES, counted from line 240

def converted(r): return r['mcycle'] == 0 and r['IR'] == 0xea and r['ops'] == 256         # made by to_ss1()
def ready(r): return r['line'] == 240 and (r['mcycle'] == 1 and r['IR'] != 0 or converted(r))

def to_fcs(st, rom):
    """The state must be one cycle after the start of an instruction in line 240, as NESTang makes them since FPGA build 9"""
    r = st['r']
    cart = Cart(rom, st['mapper'], r, st); extra = chip(rom, st['mapper']).to_fcs(cart)
    b = lambda *v: bytes(v)
    i4 = lambda v: struct.pack('<i', v)
    begun = 0 if converted(r) else 1                            # cycles since the start of the instruction
    dots = r['cycle'] - 3 * begun
    irq = (0x200 if r['f_irq'] else 0) | (0x100 if r['d_irq'] else 0) | (1 if cart.irq else 0)
    p = r['P'] & 0xcf | 0x20
    cpu = [('PC', struct.pack('<H', r['PC'] - begun & 0xffff)), ('A', b(r['A'])), ('X', b(r['X'])), ('Y', b(r['Y'])), ('S', b(r['S'])),
           ('P', b(p)), ('DB', b(r['open_bus'])), ('RAM', st['ram'])]
    cpu2 = [('JAMM', b(0)), ('IQLB', struct.pack('<I', irq)), ('ICoa', i4(0)), ('ICou', i4(-(dots + NMI_LATE) * 16)), ('TSBS', bytes(8)), ('MooP', b(p))]
    ctrl = r['t'] >> 10 & 3 | r['incr'] << 2 | r['obj_patt'] << 3 | r['bg_patt'] << 4 | r['obj_size'] << 5 | r['nmi_on'] << 7
    mask = r['gray'] | r['bg_clip'] << 1 | r['obj_clip'] << 2 | r['bg_on'] << 3 | r['obj_on'] << 4 | r['emphasis'] << 5
    status = r['nmi_flag'] << 7 | r['spr0_hit'] << 6 | r['spr_overflow'] << 5
    pal = bytearray(c & 63 for c in st['palette']); pal[4] = pal[8] = pal[12] = pal[0]     # FCEUX draws with these copies
    ppu = [('NTAR', st['vram']), ('PRAM', bytes(pal)), ('SPRA', st['oam']), ('PPUR', b(ctrl, mask, status, r['oam_ptr'])),
           ('KOOK', b(r['even'])), ('DEAD', b(0)), ('PSPL', b(r['oam_ptr'])), ('XOFF', b(r['x'])), ('VTGL', b(r['toggle'])),
           ('RADD', struct.pack('<H', r['v'])), ('TADD', struct.pack('<H', r['t'])), ('VBUF', b(r['vram_latch'])), ('PGEN', b(r['ppu_bus']))]
    pad = [('JYRB', b(8, 8)), ('JOYS', bytes(4)), ('LSTS', b(r['joy_out'] & 1))]
    psg = bytearray(16); snd = []
    for i in 0, 1:
        q = lambda n: r[f'q{i}_{n}']
        psg[i * 4] = q('duty') << 6 | q('env_loop') << 5 | q('env_off') << 4 | q('vol')
        psg[i * 4 + 1] = q('sw_on') << 7 | q('sw_period') << 4 | q('sw_neg') << 3 | q('sw_shift')
        psg[i * 4 + 2] = q('period') & 255; psg[i * 4 + 3] = q('period') >> 8
        snd.append((f'CRF{i + 1}', i4(q('period'))))
    psg[8] = r['t_ctrl'] << 7 | r['t_lin_period']; psg[10] = r['t_period'] & 255; psg[11] = r['t_period'] >> 8
    psg[12] = r['n_env_loop'] << 5 | r['n_env_off'] << 4 | r['n_vol']; psg[14] = r['n_short'] << 7 | r['n_period']
    for i, n in enumerate(('q0_', 'q1_', 'n_')):
        reload = r[n + 'env_reload']
        snd += [(f'E{i}SP', b(r[n + 'vol'])), (f'E{i}MO', b(r[n + 'env_loop'] << 1 | r[n + 'env_off'])),
                (f'E{i}D1', b((r[n + 'vol'] if reload else r[n + 'env_div']) + 1)), (f'E{i}DV', b(15 if reload else r[n + 'env']))]
    for i, n in enumerate(('q0_', 'q1_', 't_', 'n_')): snd.append((f'LEN{i}', i4(r[n + 'len'] + 1 if r[n + 'on'] else 0)))
    pos = FRAME_AT.get(r['f_pos'], 0)
    events = FRAME_EVENTS[:3] + [FRAME_EVENTS[4 if r['f_mode'] else 3]]
    k = next((i for i, e in enumerate(events) if e > pos), 0)
    snd += [('FHCN', i4(max(1, events[k] - pos) * 2 * 48)), ('FCNT', b(k + 1 & 3)), ('PSG', bytes(psg)), ('ENCH', b(r['enabled'])),
            ('IQFM', b(r['f_mode'] << 1 | r['f_irq_off'])), ('NREG', struct.pack('<H', r['n_shift'])), ('TRIM', b(r['t_reload'])),
            ('TRIC', b(r['t_lin'])), ('SWEE', b(r['q0_sw_on'] << 7, r['q1_sw_on'] << 7)), ('SWCT', b(r['q0_sw_div'] + 1, r['q1_sw_div'] + 1)),
            ('SIRQ', b(r['d_irq'] << 7 | r['f_irq'] << 6)),
            ('5ACC', i4(max(1, (DMC_END - DMC_AT.get(r['d_timer'], 0)) % len(DMC) * 2))), ('5BIT', b(r['d_bits'])), ('5ADD', i4(r['d_addr'])),
            ('5SIZ', i4(r['d_left'] + 1 if r['d_on'] else 0)), ('5SHF', b(r['d_shift'])), ('5HVD', b(r['d_full'])),
            ('5HVS', b(1 - r['d_silence'])), ('5SZL', b(r['d_length'])), ('5ADL', b(r['d_start'])),
            ('5FMT', b(r['d_irq_on'] << 7 | r['d_loop'] << 6 | r['d_freq'])), ('RWDA', b(r['d_vol']))]
    have = {n for n, _ in extra}
    # FCEUX takes only the values with the names and sizes that it has for the game, and skips the others
    if 'WRAM' not in have: extra += [('WRAM', st['cartram'] * n) for n in (1, 2, 4)]
    if 'CHRR' not in have: extra.append(('CHRR', st['chr']))
    if cart.four_screen and len(st['region']) == 8192: ppu[0] = ('NTAR', st['region'][4096:6144]); extra.append(('EXNR', st['region'][6144:8192]))
    for n in cart.notes: print('Note:', n)
    return [(1, cpu), (2, cpu2), (3, ppu), (4, pad), (5, snd), (16, extra)]

def to_ss1(f, rom):
    """Starts where FCEUX stopped: before an instruction in line 240. A NOP is the instruction that has just finished"""
    g = lambda k, n: int.from_bytes(f[k, n], 'little')
    a = lambda k, n: f[k, n]
    count = struct.unpack('<i', a(2, 'ICou'))[0]
    if count > 48: sys.exit('This FCEUX state was not saved at the start of a frame')
    if g(2, 'JAMM'): sys.exit('The game in this state has crashed')
    r = dict.fromkeys((n for n, _ in fields_of(rom)), 0)
    irq = g(2, 'IQLB'); ctrl, mask, status, oam = a(3, 'PPUR'); sirq = g(5, 'SIRQ')
    r.update(pad1=255, pad2=255, odd=1, PC=g(1, 'PC'), IR=0xea, S=g(1, 'S'), ops=256, wrn=1, A=g(1, 'A'), X=g(1, 'X'), Y=g(1, 'Y'), P=g(1, 'P') | 0x30,
             irq_n=0 if irq & 0x301 else 1, nmi_n=1, open_bus=g(1, 'DB'), joy_out=g(4, 'LSTS') & 1,
             cycle=min(max(-count // 16 - NMI_LATE, 0), 330), line=240, even=g(3, 'KOOK'), incr=ctrl >> 2 & 1, v=g(3, 'RADD') & 0x7fff, t=g(3, 'TADD') & 0x7fff,
             x=g(3, 'XOFF') & 7, toggle=g(3, 'VTGL') & 1, oam_ptr=oam, spr_overflow=status >> 5 & 1, spr0_hit=status >> 6 & 1,
             obj_patt=ctrl >> 3 & 1, bg_patt=ctrl >> 4 & 1, obj_size=ctrl >> 5 & 1, nmi_on=ctrl >> 7, gray=mask & 1, bg_clip=mask >> 1 & 1,
             obj_clip=mask >> 2 & 1, bg_on=mask >> 3 & 1, obj_on=mask >> 4 & 1, emphasis=mask >> 5, rendering=1 if mask & 0x18 else 0,
             vram_latch=g(3, 'VBUF'), ppu_bus=g(3, 'PGEN'))
    psg = a(5, 'PSG'); r['enabled'] = r['enabled_1'] = g(5, 'ENCH') & 31
    for i, n, halt in (0, 'q0_', psg[0] >> 5 & 1), (1, 'q1_', psg[4] >> 5 & 1), (2, 't_', psg[8] >> 7), (3, 'n_', psg[12] >> 5 & 1):
        c = min(g(5, f'LEN{i}'), 255); left = max(c - 1, 0)
        r.update({n + 'halt': halt, n + 'len': left, n + 'len_next': left if halt or not left else left - 1,
                  n + 'on': 1 if c else 0, n + 'on_1': 1 if c else 0, n + 'clear': 1 if not halt and not left else 0})
    for i, n in enumerate(('q0_', 'q1_', 'n_')):
        mode = g(5, f'E{i}MO')
        r.update({n + 'env_div': min(max(g(5, f'E{i}D1') - 1, 0), 15), n + 'env_loop': mode >> 1 & 1, n + 'env_off': mode & 1,
                  n + 'vol': g(5, f'E{i}SP') & 15, n + 'env': g(5, f'E{i}DV') & 15})
    for i, n in enumerate(('q0_', 'q1_')):
        sw, period = psg[i * 4 + 1], g(5, f'CRF{i + 1}') & 0x7ff
        r.update({n + 'duty': psg[i * 4] >> 6, n + 'sw_on': sw >> 7, n + 'sw_neg': sw >> 3 & 1, n + 'sw_period': sw >> 4 & 7,
                  n + 'sw_div': min(max(a(5, 'SWCT')[i] - 1, 0), 7), n + 'sw_shift': sw & 7, n + 'period': period, n + 'timer': period})
    period = psg[10] | (psg[11] & 7) << 8
    r.update(t_period=period, t_applied=period, t_timer=period, t_lin_period=psg[8] & 127, t_lin_period_1=psg[8] & 127, t_lin=g(5, 'TRIC') & 127,
             t_ctrl=psg[8] >> 7, t_reload=g(5, 'TRIM') & 1, t_latch=15,
             n_short=psg[14] >> 7, n_period=psg[14] & 15, n_shift=g(5, 'NREG') & 0x7fff, n_timer=NOISE[psg[14] & 15])
    fmt, size, addr, full = g(5, '5FMT'), g(5, '5SIZ'), g(5, '5ADD') & 0x7fff, 1 if g(5, '5HVD') else 0
    on = 1 if size else 0
    prg = rom[16 + (512 if rom[6] & 4 else 0):][:rom[4] * 16384]
    chr_rom = rom[16 + (512 if rom[6] & 4 else 0) + len(prg):]      # NESTang keeps it in memory that it saves too
    acc = min(max(struct.unpack('<i', a(5, '5ACC'))[0] // 2, 1), len(DMC) - 1)
    r.update(d_irq_on=fmt >> 7, d_loop=fmt >> 6 & 1, d_freq=fmt & 15, d_start=g(5, '5ADL'), d_length=g(5, '5SZL'), d_left=max(size - 1, 0) & 0xfff,
             d_buffer=prg[(addr - 1) % len(prg)] if full else 0,                    # FCEUX does not store it
             d_timer=DMC[(DMC_END - acc) % len(DMC)], d_vol=g(5, 'RWDA') & 127, d_vol_next=g(5, 'RWDA') & 127,
             d_silence=0 if g(5, '5HVS') else 1, d_full=full, d_shift=g(5, '5SHF'), d_bits=g(5, '5BIT') & 7,
             d_on=on, d_on_1=on, d_on_2=on, d_on_3=on, d_addr=addr, d_irq=sirq >> 7)
    fm, k = g(5, 'IQFM'), g(5, 'FCNT') - 1 & 3
    r.update(f_irq=sirq >> 6 & 1, f_irq_buf=sirq >> 6 & 1, f_mode=fm >> 1 & 1, f_mode_2=fm >> 1 & 1, f_irq_off=fm & 1,
             f_pos=FRAME[max(0, FRAME_EVENTS[4 if k == 3 and fm & 2 else k] - g(5, 'FHCN') // 96)])
    pal = bytearray(a(3, 'PRAM')); pal[16] = pal[0]
    oam = bytes(v & 0xe3 if i & 3 == 2 else v for i, v in enumerate(a(3, 'SPRA')))
    fit = lambda n, size: (f.get((16, n), b'') + bytes(size))[:size]
    m = mapper_of(rom); size = region(m, rom[6] & 8)
    st = {'rom_sum': nes_sum(words(rom[:len(rom) // 4 * 4])), 'mapper': m, 'r': r, 'oam': oam, 'palette': bytes(pal), 'ram': a(1, 'RAM'),
          'vram': a(3, 'NTAR'), 'chr': chr_rom[:8192].ljust(8192, b'\0') if rom[5] else fit('CHRR', 8192), 'cartram': fit('WRAM', 8192), 'region': bytes(size)}
    cart = Cart(rom, m, r, st, f); cart.irq = bool(irq & 1)
    try: chip(rom, m).to_ss1(cart)
    except KeyError as e: sys.exit(e.args[0])
    if cart.four_screen and size == 8192: st['region'] = bytes(4096) + a(3, 'NTAR') + fit('EXNR', 2048)
    for n in cart.notes: print('Note:', n)
    return st

def advance(rom, state, sim, firmware):
    """Let the simulator run the game to the next point where FCEUX can take over, less than a frame later"""
    with tempfile.TemporaryDirectory() as tmp:
        img, out = tmp + '/sd.img', tmp + '/out.ss1'
        shutil.copy(rom, tmp + '/game.nes'); shutil.copy(state, tmp + '/in.ss1')
        with open(img, 'wb') as f: f.truncate(64 << 20)
        subprocess.run(['mformat', '-i', img, '-F', '::'], check=True)
        subprocess.run(['mcopy', '-i', img, tmp + '/game.nes', '::game.nes'], check=True)
        t = 1640 + os.path.getsize(rom) / 1024 * 4.6            # the game has loaded
        cmd = [sim, '--headless', '--fast-boot', '--skip', '100', '--firmware', firmware, '--sd', img, '--press', '500:a',
               '--press', '1150:down:60', '--press', '1500:a', '--load-state', f'{t:.0f}:{tmp}/in.ss1',
               '--save-state', f'1:{out}', '--ms', f'{t + 100:.0f}']
        r = subprocess.run(cmd, cwd=ROOT + '/src/assets', stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors='replace')
        if not os.path.exists(out): sys.exit('The simulator could not run this state:\n' + r.stdout[-600:])
        with open(rom, 'rb') as f: return read_ss1(out, f.read())

def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('game'); p.add_argument('state', help='.ss1, or .fc0 to .fc9')
    p.add_argument('out', nargs='?', help='default: same folder and name, with the other ending')
    p.add_argument('--force', action='store_true', help='overwrite')
    p.add_argument('--sim', default=ROOT + '/verilator/obj_dir/Vnestang_top')
    p.add_argument('--firmware', default=ROOT + '/firmware/firmware.bin')
    a = p.parse_args()
    with open(a.game, 'rb') as f: rom = f.read()
    if rom[:4] != b'NES\x1a': sys.exit(f'{a.game}: not a .nes file')
    with open(a.state, 'rb') as f: magic = f.read(4)
    to_board = magic == b'FCSX'
    out = a.out or os.path.splitext(a.state)[0] + ('.ss1' if to_board else '.fc0')
    if os.path.exists(out) and not a.force: sys.exit(f'{out} exists. Use --force to replace it')
    if to_board: write_ss1(out, to_ss1(read_fcs(a.state), rom), rom)
    else:
        st = read_ss1(a.state, rom)
        if not ready(st['r']):
            if st['mapper']: sys.exit('This state is from an FPGA build before 9. Load it on the board and save it again')
            for f in a.sim, a.firmware:
                if not os.path.exists(f): sys.exit(f'{f} is missing. Build it first, see verilator/README.md')
            print('Running the simulator, please wait a minute or two...', flush=True)
            st = advance(a.game, a.state, a.sim, a.firmware)
        write_fcs(out, to_fcs(st, rom))
    print('Written:', out)

if __name__ == '__main__':
    try: main()
    except OSError as e: sys.exit(f'{e.filename}: {e.strerror}')
