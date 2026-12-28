"""The registers of the cartridge chips, for fcs.py: where they are in the scan chain of NESTang, and how FCEUX names them.

Each class below is one mapper module of NESTang (src/mappers). It has
  fields(m)       the bits of the module in the scan chain, from its input to its output, as in the source
  to_fcs(c)       a list of (name, bytes) for the state of FCEUX
  to_ss1(c)       sets the fields from the values of FCEUX
c is a Cart. The mirroring bits of FCEUX are 0 horizontal, 1 vertical, 2 and 3 one screen.
"""
import struct

H, V = 0, 1


def W(text):
    """'a:3 b,c:8' -> [('m_a', 3), ('m_b', 8), ('m_c', 8)]"""
    return [('m_' + n, int(w)) for part in text.split() for names, w in [part.split(':')] for n in names.split(',')]


def names(prefix, n): return ','.join(f'{prefix}{i}' for i in range(n))


class Cart:
    """One game. Get and set the fields of the mapper with c['name'], values of FCEUX with c.f('NAME', size)"""
    def __init__(self, rom, mapper, r, st, fcs=None):
        rom = with_mmc6(rom)
        self.rom, self.mapper, self.r, self.st, self.fcs = rom, mapper, r, st, fcs
        self.vertical = rom[6] & 1
        self.four_screen = rom[6] >> 3 & 1
        nes2 = rom[7] & 0xc == 8
        self.submapper = rom[8] >> 4 if nes2 else 0
        self.chr_ram = rom[5] == 0
        self.irq = False                    # the chip asks for an interrupt
        self.notes = []

    def __getitem__(self, n): return self.r['m_' + n]

    def __setitem__(self, n, v):
        assert 'm_' + n in self.r, n
        self.r['m_' + n] = int(v)

    def many(self, prefix, n): return bytes(self[f'{prefix}{i}'] & 255 for i in range(n))

    def set_many(self, prefix, values, mask=255):
        for i, v in enumerate(values): self[f'{prefix}{i}'] = v & mask

    def f(self, name, size=1):
        """Value of FCEUX. A single byte as a number"""
        v = self.fcs.get((16, name))
        if v is None or len(v) != size: raise KeyError(f'{name} ({size} bytes) is not in this FCEUX state')
        return v[0] if size == 1 else v

    def n(self, name, size): return int.from_bytes(self.f(name, size), 'little')

    def a12(self): return self.r['v'] >> 12 & 1         # the PPU address on the bus outside of the picture


def le(v, size): return (v & (1 << size * 8) - 1).to_bytes(size, 'little')
def b(*v): return bytes(x & 255 for x in v)


class Nothing:
    def fields(m): return []
    def to_fcs(c): return []
    def to_ss1(c): pass


class Mapper28:                             # 2, 3, 7, 94, 97, 180, 185: a single latch in FCEUX
    MODE = {2: 15, 94: 15, 97: 14, 180: 14, 7: 12, 3: 0, 185: 0}
    SEL = {2: 1, 7: 1, 180: 1, 3: 0, 185: 4, 97: 6, 94: 7}
    def fields(m): return W('a53chr:2 inner:4 mode:6 outer:6 selreg:3 security:4')
    def to_fcs(c):
        m, i, mode = c.mapper, c['inner'], c['mode']
        if m == 185: return [('DREG', b(c['security'] & 3 | (c['security'] >> 2) << 4))]
        return [('LATC', b({2: i | (c['outer'] >> 3) << 4, 3: c['a53chr'], 7: i | (mode & 1) << 4, 94: i << 2, 180: i,
                            97: i | (mode & 1) << 6 | ((mode >> 1 ^ mode) & 1) << 7}[m]))]
    def to_ss1(c):
        m = c.mapper; v = c.f('DREG' if m == 185 else 'LATC')
        mirror = 2 if c.vertical else 3
        if m == 7: mirror = v >> 4 & 1
        if m == 97: mirror = v >> 6 & 1 | (v >> 6 ^ v >> 7) % 2 << 1
        c['mode'] = Mapper28.MODE[m] << 2 | mirror; c['selreg'] = Mapper28.SEL[m]
        c['outer'] = 0 if m in (7, 180) else (v >> 4 & 7) << 3 | 7 if m == 2 else 63
        if m == 3: c['a53chr'] = v & 3
        elif m == 185: c['security'] = v & 3 | (v >> 4 & 3) << 2
        else: c['inner'] = v >> 2 & 15 if m == 94 else v & 15


class MMC1:
    def fields(m): return W('shift,control,chr0,chr1,prg:5 delay:1')
    def to_fcs(c):
        s = c['shift'] or 16; k = 4 - (s & -s).bit_length() + 1         # number of bits written, below them a 1
        return [('DREG', b(c['control'], c['chr0'], c['chr1'], c['prg'])), ('LRST', bytes(8)), ('BFFR', b(s >> 5 - k)), ('BFRS', b(k))]
    def to_ss1(c):
        c['control'], c['chr0'], c['chr1'], c['prg'] = (v & 31 for v in c.f('DREG', 4))
        k = min(c.f('BFRS'), 4); c['shift'] = (c.f('BFFR') << 5 - k | 1 << 4 - k) & 31


class MMC2:                                 # 9 and 10
    def fields(m): return W('prg:4 c0a,c0b,c1a,c1b:5 mirroring,latch0,latch1:1')
    def to_fcs(c):
        return [('CREG', b(c['c0a'], c['c0b'], c['c1a'], c['c1b'])), ('PREG', b(c['prg'])), ('MIRR', b(c['mirroring'] ^ 1)),
                ('LAT0', b(c['latch0'])), ('LAT1', b(c['latch1']))]
    def to_ss1(c):
        c['c0a'], c['c0b'], c['c1a'], c['c1b'] = (v & 31 for v in c.f('CREG', 4))
        c['prg'] = c.f('PREG') & 15; c['mirroring'] = c.f('MIRR') & 1 ^ 1; c['latch0'] = c.f('LAT0') & 1; c['latch1'] = c.f('LAT1') & 1


class MMC3:                                 # and the chips that look like it. FCEUX has a separate file for many of them
    CHR_RAM = {74: (6144, 2048), 191: (6144, 2048), 194: (6144, 2048), 192: (4096, 4096), 195: (4096, 4096), 119: (0, 8192)}
    def fields(m): return W('irq_reg:5 select:3 prg_mode,chr_mode,mirroring,irq_enable,irq_reload:1 latch,counter:8 ram_enable,ram_protect:4 '
                            'chr0,chr1,chr2,chr3,chr4,chr5:8 prg0,prg1,prg2:6 a12_ctr:4 last_a12:1')

    def regs206(c): return b(c['chr0'] & 31, c['chr1'] & 31, *(c[f'chr{i}'] & 63 for i in range(2, 6)), c['prg0'] & 15, c['prg1'] & 15)

    def to_fcs(c):
        m, p, x = c.mapper, c.many('prg', 3), c.many('chr', 6)
        raw = b(x[0] << 1, x[1] << 1) + x[2:]                   # the first two are for 2 KB, without their lowest bit
        nametable = lambda bit: b(*[(x[0] << 1) >> bit & 1] * 2, *[(x[1] << 1) >> bit & 1] * 2, *(v >> bit & 1 for v in x[2:]))
        c.irq = c['irq_reg'] >> 4 if m == 48 else c['irq_reg'] & 1
        if m == 112: return [('CMD', b(c['select'])), ('MIRR', b(c['mirroring'] ^ 1)), ('BANK', b(0)), ('REGS', p[:2] + raw)]
        if m == 206: return [('CMD', b(c['select'])), ('DREG', MMC3.regs206(c))]
        if m in (88, 154): return [('CMD', b(c['select'])), ('MIRR', b(c['mirroring'] ^ 1)), ('REGS', raw + p[:2])]
        if m in (33, 48):
            count = c['latch'] ^ 255 if c['irq_reload'] else 256 - c['counter']
            return [('PREG', p[:2] + x), ('MIRR', b(c['mirroring'])), ('IRQA', b(c['irq_enable'] and not c.irq)),
                    ('IRQC', le(count, 2)), ('IRQL', le(c['latch'] ^ 255, 2))]
        if m in (80, 207):
            return [('PREG', p), ('CREG', raw), ('MIRR', b(c['mirroring'])), ('WRME', b(0xa3 if c['ram_enable'] & 8 else 0xff)),
                    ('WRAM', c.st['cartram'][:128] * 2), ('MCCH', nametable(7)), ('LPPU', bytes(4))]
        if m == 95:
            return [('CMDR', b(c['select'])), ('PREG', p[:2] + b'\xfe'), ('CREG', bytes(v & 31 for v in raw)), ('MCCH', nametable(5)), ('LPPU', bytes(4))]
        if m == 82: return [('REGS', raw + p), ('CTRL', b(c['chr_mode'] << 1 | c['mirroring']))]
        ram6 = c['ram6_enabled'] if 'm_ram6_enabled' in c.r else 0
        out = [('REGS', raw + p[:2]), ('CMD', b(c['select'] | ram6 << 5 | c['prg_mode'] << 6 | c['chr_mode'] << 7)), ('A000', b(c['mirroring'] ^ 1)),
               ('A001', b((c['ram_enable'] >> 3) << 7 | (c['ram_protect'] >> 3) << 6 | (c['ram6'] << 4 if ram6 else 0))),
               ('IRQR', b(c['irq_reload'])), ('IRQC', b(c['counter'])), ('IRQL', b(c['latch'])), ('IRQA', b(c['irq_enable'])), ('KTEX', b(0))]
        if m == 4: out.append(('DREG', MMC3.regs206(c)))        # some files say 4 for a game of mapper 206, and FCEUX knows better
        if m == 118: out.append(('PPUC', b(0)))
        if m in (37, 47, 205): out.append(('EXPR', b({37: c['block'] >> 1, 47: c['block47'], 205: (c['block'] & 3) << 4}[m])))
        if m in MMC3.CHR_RAM: at, size = MMC3.CHR_RAM[m]; out.append(('CHRR', c.st['region'][at:at + size]))
        return out

    def to_ss1(c):
        m = c.mapper
        c['prg2'] = 62; c['mirroring'] = c.vertical; c['last_a12'] = c.a12(); c['a12_ctr'] = 15 * c.a12()
        if c.submapper == 3: c['a12_ctr'] = 7
        def raw(v): c.set_many('chr', b(v[0] >> 1, v[1] >> 1) + v[2:6])
        def prg(v): c.set_many('prg', v, 63)
        if m == 112:
            v = c.f('REGS', 8); prg(v[:2]); raw(v[2:]); c['select'] = c.f('CMD') & 7; c['mirroring'] = c.f('MIRR') & 1 ^ 1; c['ram_enable'] = 15
        elif m == 206 or m == 4 and (16, 'REGS') not in c.fcs and (16, 'DREG') in c.fcs: v = c.f('DREG', 8); c.set_many('chr', v[:6]); prg(v[6:]); c['select'] = c.f('CMD') & 7
        elif m in (88, 154):
            v = c.f('REGS', 8); raw(v); prg(v[6:]); c['select'] = c.f('CMD') & 7
            if m == 154: c['mirroring'] = c.f('MIRR') & 1 ^ 1
        elif m in (33, 48):
            v = c.f('PREG', 8); prg(v[:2]); c.set_many('chr', v[2:]); c['mirroring'] = c.f('MIRR') & 1
            if m == 48:
                n, latch = c.n('IRQC', 2), c.f('IRQL', 2)[0]
                c['latch'] = latch ^ 255; c['irq_enable'] = c.f('IRQA') & 1 or c.irq
                if n == latch: c['irq_reload'] = 1
                else: c['counter'] = 256 - min(n, 256) & 255
        elif m in (80, 207):
            prg(c.f('PREG', 3)); raw(c.f('CREG', 6))
            if m == 80:
                c['mirroring'] = c.f('MIRR') & 1; on = c.f('WRME') == 0xa3; c['ram_enable'] = 8 * on; c['ram_protect'] = 8 * (not on)
                c.st['cartram'] = c.f('WRAM', 256)[:128] + bytes(8064)
        elif m == 95:
            v, nt = c.f('CREG', 6), c.f('MCCH', 8); prg(c.f('PREG', 3)[:2]); c['select'] = c.f('CMDR') & 7
            raw(bytes(v[i] & 31 | (nt[j] & 1) << 5 for i, j in enumerate((0, 2, 4, 5, 6, 7))))
        elif m == 82:
            v = c.f('REGS', 9); raw(v); prg(v[6:]); c['chr_mode'] = c.f('CTRL') >> 1 & 1; c['mirroring'] = c.f('CTRL') & 1; c['ram_enable'] = 7
        else:
            v, cmd, wram = c.f('REGS', 8), c.f('CMD'), c.f('A001'); raw(v); prg(v[6:])
            c['select'] = cmd & 7; c['prg_mode'] = cmd >> 6 & 1; c['chr_mode'] = cmd >> 7; c['mirroring'] = c.f('A000') & 1 ^ 1
            c['ram_enable'] = 15 * (wram >> 7); c['ram_protect'] = 15 * (wram >> 6 & 1)
            c['irq_reload'] = c.f('IRQR') & 1; c['counter'] = c.f('IRQC'); c['latch'] = c.f('IRQL'); c['irq_enable'] = c.f('IRQA') & 1
            if 'm_ram6' in c.r: c['ram6_enabled'] = cmd >> 5 & 1; c['ram6'] = wram >> 4 & 3
            if m in (37, 47, 205):
                e = c.f('EXPR'); c['block47'] = e & 1
                c['block'] = {37: (0, 3, 4, 7)[e & 3], 47: e & 1, 205: e >> 4 & 3}[m]
            if m in MMC3.CHR_RAM:
                at, size = MMC3.CHR_RAM[m]; c.st['region'] = (bytes(at) + c.f('CHRR', size)).ljust(8192, b'\0')
        if c.irq: c['irq_reg'] = 31


class MMC3Block(MMC3):                      # 37, 47, 205
    def fields(m): return MMC3.fields(m) + W('block47:1 block:3')


class MMC6(MMC3):                           # 4, submapper 1
    def fields(m): return MMC3Block.fields(m) + W('ram6_enabled:1 ram6:2')


class Rambo1:
    def fields(m): return W('a12_edge:1 a12_ctr:2 select:4 prg_mode,chr_k,chr_mode,mirroring,irq_enable,irq_reload:1 latch,counter:8 irq_delay:2 '
                            'chr0,chr1,chr2,chr3,chr4,chr5,chr8,chr9:8 prg0,prg1,prg2:6 cycle_mode,next_cycle_mode:1 cycles:2 irq:1')
    def to_fcs(c):
        c.irq = c['irq']
        return [('REGS', c.many('chr', 6) + b(c['prg0'], c['prg1'], c['chr8'], c['chr9'], c['prg2'])),
                ('CMDR', b(c['select'] | c['chr_k'] << 5 | c['prg_mode'] << 6 | c['chr_mode'] << 7)), ('MIRR', b(c['mirroring'] ^ 1)),
                ('RMOD', b(c['irq_reload'])), ('IRQM', b(c['next_cycle_mode'])), ('IRQC', b(c['latch'] if c['irq_reload'] else c['counter'] - 2)),
                ('IRQA', b(c['irq_enable'])), ('IRQL', b(c['latch']))]
    def to_ss1(c):
        v, cmd = c.f('REGS', 11), c.f('CMDR')
        c.set_many('chr', v[:6]); c['prg0'], c['prg1'], c['prg2'] = v[6] & 63, v[7] & 63, v[10] & 63; c['chr8'], c['chr9'] = v[8], v[9]
        c['select'] = cmd & 15; c['chr_k'] = cmd >> 5 & 1; c['prg_mode'] = cmd >> 6 & 1; c['chr_mode'] = cmd >> 7; c['mirroring'] = c.f('MIRR') & 1 ^ 1
        n = c.f('IRQC'); c['latch'] = c.f('IRQL'); c['irq_enable'] = c.f('IRQA') & 1; c['cycle_mode'] = c['next_cycle_mode'] = c.f('IRQM') & 1
        if c.f('RMOD') and n == c['latch']: c['irq_reload'] = 1
        else: c['counter'] = n + 2 & 255
        c['a12_ctr'] = 3 * c.a12(); c['irq'] = c.irq


class Mapper13:
    def fields(m): return W('chr:2')
    def to_fcs(c): return [('LATC', b(c['chr'])), ('CHRR', c.st['region'])]
    def to_ss1(c): c['chr'] = c.f('LATC') & 3; c.st['region'] = c.f('CHRR', 16384)


class Mapper34:
    def fields(m): return W('prg:6 chr0,chr1:4')
    def to_fcs(c): return [('REGS', b(c['prg'], c['chr0'], c['chr1']))]
    def to_ss1(c): v = c.f('REGS', 3); c['prg'] = v[0] & 63; c['chr0'] = v[1] & 15; c['chr1'] = v[2] & 15


class Mapper66:                             # 11, 38, 46, 66, 86, 87, 101, 140, 145, 149
    def fields(m): return W('prg:5 chr:7')
    def to_fcs(c):
        p, x = c['prg'], c['chr']
        if c.mapper == 46: return [('REG0', b(p >> 1 | (x >> 3) << 4)), ('REG1', b(p & 1 | (x & 7) << 4))]
        return [('LATC', b({66: p << 4 | x, 140: p << 4 | x, 11: x << 4 | p, 38: x << 2 | p, 86: (x >> 2) << 6 | p << 4 | x & 3,
                            87: x >> 1 & 1 | (x & 1) << 1, 101: x, 145: x << 7, 149: x << 7}[c.mapper]))]
    def to_ss1(c):
        if c.mapper == 46: r0, r1 = c.f('REG0'), c.f('REG1'); c['prg'] = (r0 & 15) << 1 | r1 & 1; c['chr'] = (r0 >> 4) << 3 | r1 >> 4 & 7; return
        v = c.f('LATC')
        c['prg'], c['chr'] = {66: (v >> 4 & 3, v & 3), 140: (v >> 4 & 3, v & 15), 11: (v & 3, v >> 4), 38: (v & 3, v >> 2 & 3),
                              86: (v >> 4 & 3, (v >> 6 & 1) << 2 | v & 3), 87: (0, v >> 1 & 1 | (v & 1) << 1), 101: (0, v & 15),
                              145: (0, v >> 7), 149: (0, v >> 7)}[c.mapper]


class Mapper71:                             # and 232
    def fields(m): return W('prg:4 screen:1')
    def to_fcs(c):
        p = c['prg']
        if c.mapper == 232: return [('BANK', b((p >> 3) << 4 | (p >> 2 & 1) << 3)), ('PREG', b(p & 3))]
        return [('PREG', b(p)), ('MIRR', b(0 if c.vertical else 2 + c['screen']))]
    def to_ss1(c):
        if c.mapper == 232: v = c.f('BANK'); c['prg'] = (v >> 4 & 1) << 3 | (v >> 3 & 1) << 2 | c.f('PREG') & 3; c['screen'] = v >> 4 & 1
        else: c['prg'] = c.f('PREG') & 15; c['screen'] = c.f('MIRR') & 1


class Mapper79:                             # 79, 113, 133, 146, 148
    def fields(m): return W('prg:3 chr:4 mirroring:1')
    def to_fcs(c):
        p, x = c['prg'], c['chr']
        two = [('CREG', b(x & 7)), ('PREG', b(p & 1))] if c.mapper == 79 else []       # some files say 79 for a game of mapper 113
        return two + [('LATC', b(p << 2 | x & 3 if c.mapper == 133 else c['mirroring'] << 7 | (x >> 3) << 6 | p << 3 | x & 7))]
    def to_ss1(c):
        if (16, 'LATC') not in c.fcs and c.mapper == 79: c['prg'] = c.f('PREG') & 1; c['chr'] = c.f('CREG') & 7; return
        v = c.f('LATC')
        if c.mapper == 133: c['prg'] = v >> 2 & 1; c['chr'] = v & 3
        else: c['prg'] = v >> 3 & 7; c['chr'] = v & 7 | (v >> 6 & 1) << 3; c['mirroring'] = v >> 7


class Mapper225:                            # and 255
    def fields(m): return W('bank_mode:15 ram3,ram2,ram1,ram0:4')
    def to_fcs(c):
        a = c['bank_mode']; hi = (a >> 14) << 6
        return [('PROT', c.many('ram', 4)), ('PRG', b(a >> 6 & 63 | hi)), ('CHR', b(a & 63 | hi)), ('MODE', b(a >> 12 & 1)), ('MIRR', b(a >> 13 & 1))]
    def to_ss1(c):
        p, x = c.f('PRG'), c.f('CHR'); c.set_many('ram', c.f('PROT', 4), 15)
        c['bank_mode'] = (p >> 6 & 1) << 14 | (c.f('MIRR') & 1) << 13 | (c.f('MODE') & 1) << 12 | (p & 63) << 6 | x & 63


class Mapper228:
    def fields(m): return W('address:9 chr:6')
    def to_fcs(c): return [('MRAM', bytes(4)), ('AREG', le(0x8000 | c['address'] << 5 | c['chr'] >> 2, 2)), ('VREG', b(c['chr'] & 3))]
    def to_ss1(c): a = c.n('AREG', 2); c['address'] = a >> 5 & 511; c['chr'] = (a & 15) << 2 | c.f('VREG') & 3


class Mapper91:
    def fields(m): return W('chr0,chr1,chr2,chr3:8 prg0,prg1:4 outer_chr:1 outer_prg:2 irq_enable,irq:1 count,last_count:6 last_a12:1')
    def to_fcs(c):
        c.irq = c['irq']
        return [('CREG', c.many('chr', 4)), ('PREG', c.many('prg', 2)), ('IRQA', b(c['irq_enable'])), ('IRQC', b(8 if c.irq else c['count'] >> 3))]
    def to_ss1(c):
        c.set_many('chr', c.f('CREG', 4)); c.set_many('prg', c.f('PREG', 2), 15); c['irq_enable'] = c.f('IRQA') & 1; c['irq'] = c.irq
        c['count'] = c['last_count'] = c.f('IRQC') * 8 & 63; c['last_a12'] = c.a12()


class Mapper68:
    def fields(m): return W('chr0,chr1,chr2,chr3,nt0,nt1:7 prg:4 ram_enable,chr_rom:1 mirroring:2')
    def to_fcs(c):
        return [('NT1', b(c['nt0'])), ('NT2', b(c['nt1'])), ('MIRR', b(c['chr_rom'] << 4 | c['mirroring'])), ('PRG', b(c['prg'] & 7)),
                ('KGME', b(c['prg'] >> 3 ^ 1)), ('CNT', bytes(4)), ('CHR', c.many('chr', 4))]
    def to_ss1(c):
        c.set_many('chr', c.f('CHR', 4), 127); c['nt0'] = c.f('NT1') & 127; c['nt1'] = c.f('NT2') & 127; v = c.f('MIRR')
        c['mirroring'] = v & 3; c['chr_rom'] = v >> 4 & 1; c['prg'] = c.f('PRG') & 7 | (c.f('KGME') & 1 ^ 1) << 3; c['ram_enable'] = 1


class Mapper69:
    def fields(m): return W(names('chr', 8) + ':8 prg0,prg1,prg2,prg3:5 mirroring:2 countdown,trigger:1 counter:16 address:4 ram_enable,ram_select,irq:1')
    def to_fcs(c):
        c.irq = c['irq']; p = c.many('prg', 4)
        # FCEUX counts and asks for the interrupt with one register, and switches it off afterwards
        return [('CMDR', b(c['address'])), ('PREG', p[1:] + b(p[0] | c['ram_select'] << 6 | c['ram_enable'] << 7)), ('CREG', c.many('chr', 8)),
                ('MIRR', b(c['mirroring'])), ('IRQA', b(c['trigger'] and not c.irq and 0x81)), ('IRQC', le(c['counter'], 4)),
                ('SCMD', b(0)), ('SREG', bytes(7) + b'\x3f' + bytes(6))]        # NESTang does not have its sound
    def to_ss1(c):
        p, a = c.f('PREG', 4), c.f('IRQA'); c.set_many('prg', p[3:] + p[:3], 31); c.set_many('chr', c.f('CREG', 8))
        c['ram_select'] = p[3] >> 6 & 1; c['ram_enable'] = p[3] >> 7; c['mirroring'] = c.f('MIRR') & 3; c['address'] = c.f('CMDR') & 15
        c['counter'] = c.n('IRQC', 4) & 0xffff; c['countdown'] = 1 if c.irq else a >> 7; c['trigger'] = 1 if c.irq else a & 1; c['irq'] = c.irq


class VRC1:
    def fields(m): return W('prg0,prg1,prg2:4 chr0,chr1:5 mirroring:1')
    def to_fcs(c):
        x, y = c['chr0'], c['chr1']
        return [('MODE', b(c['mirroring'] | (x >> 4) << 1 | (y >> 4) << 2)), ('CREG', b(x & 15, y & 15)), ('PREG', c.many('prg', 3))]
    def to_ss1(c):
        v, x = c.f('MODE'), c.f('CREG', 2); c.set_many('prg', c.f('PREG', 3), 15)
        c['mirroring'] = v & 1; c['chr0'] = x[0] & 15 | (v >> 1 & 1) << 4; c['chr1'] = x[1] & 15 | (v >> 2 & 1) << 4


VRC_IRQ = 'irq_mode,irq_after:1 latch,counter:8 scalar:7 line:2 irq_enable,timeout:1'

def vrc_to_fcs(c):
    """The dots in the scanline that the counter waits for"""
    c.irq = c['timeout'] and c['irq_enable']
    return 0 if c['irq_mode'] else max(0, 341 - 3 * (c['scalar'] + 1))

def vrc_to_ss1(c, dots):
    c['irq_enable'] = 1 if c.f('IRQA') else 0; c['irq_mode'] = 1 if c.f('IRQM') else 0; c['latch'] = c.f('IRQL')
    c['timeout'] = c.irq; c['scalar'] = min(max((341 - dots) // 3 - 1, 0), 113)
    if c.irq: c['irq_enable'] = 1


class VRC24:                                # 21, 22, 23, 25
    def fields(m): return W('prg0,prg1:5 ' + names('chr', 8) + ':9 mirroring:2 prg_mode:1 ' + VRC_IRQ)
    def to_fcs(c):
        dots, x = vrc_to_fcs(c), [c[f'chr{i}'] for i in range(8)]
        return [('PREG', c.many('prg', 2)), ('CREG', bytes(v & 255 for v in x)), ('CRGH', b''.join(le(v & 256, 2) for v in x)), ('ACNT', le(dots, 2)),
                ('CMDR', b(c['prg_mode'] << 1)), ('CMDI', b(c['irq_after'])), ('MIRR', b(c['mirroring'])), ('BIGB', b(0x20)), ('IRQC', le(c['counter'], 2)),
                ('IRQL', b(c['latch'])), ('IRQA', b(c['irq_enable'] << 1)), ('IRQM', b(c['irq_mode'] << 2))]
    def to_ss1(c):
        x, hi = c.f('CREG', 8), struct.unpack('<8H', c.f('CRGH', 16)); c.set_many('prg', c.f('PREG', 2), 31)
        c.set_many('chr', [v | h & 256 for v, h in zip(x, hi)], 511)
        c['mirroring'] = c.f('MIRR') & 3; c['prg_mode'] = c.f('CMDR') >> 1 & 1; c['irq_after'] = c.f('CMDI') & 1
        c['counter'] = c.n('IRQC', 2) & 255; vrc_to_ss1(c, struct.unpack('<h', c.f('ACNT', 2))[0])


class VRC6:                                 # 24 and 26
    def fields(m):
        return W('prg8:5 prgC:6 mirroring:2 ' + names('chr', 8) + ':8 ' + VRC_IRQ + ' mode0,mode1:1 vol0,vol1:4 vol2:6 duty0,duty1:3 '
                 'freq0,freq1,freq2,div0,div1:12 div2:13 on0,on1,on2:1 pos0,pos1:4 pos2:3 acc:8')
    def to_fcs(c):
        dots = vrc_to_fcs(c); psg = b''
        for i in 0, 1: psg += b(c[f'mode{i}'] << 7 | c[f'duty{i}'] << 4 | c[f'vol{i}'], c[f'freq{i}'], c[f'on{i}'] << 7 | c[f'freq{i}'] >> 8, 0)
        return [('PRG', b(c['prg8'], c['prgC'])), ('CHR', c.many('chr', 8)), ('MIRR', b(c['mirroring'])), ('IRQA', b(c['irq_enable'] << 1)),
                ('IRQD', b(c['irq_after'])), ('IRQL', b(c['latch'])), ('IRQC', le(c['counter'], 4)), ('CYCC', le(dots, 4)), ('IRQM', b(c['irq_mode'] << 2)),
                ('PSG1', psg), ('PSG2', b(c['vol2'], c['freq2'], c['on2'] << 7 | c['freq2'] >> 8, 0))]
    def to_ss1(c):
        p, s = c.f('PRG', 2), c.f('PSG1', 8) + c.f('PSG2', 4); c['prg8'] = p[0] & 31; c['prgC'] = p[1] & 63; c.set_many('chr', c.f('CHR', 8))
        c['mirroring'] = c.f('MIRR') & 3; c['irq_after'] = c.f('IRQD') & 1; c['counter'] = c.n('IRQC', 4) & 255
        vrc_to_ss1(c, struct.unpack('<i', c.f('CYCC', 4))[0])
        for i in 0, 1, 2:
            c[f'freq{i}'] = s[i * 4 + 1] | (s[i * 4 + 2] & 15) << 8; c[f'on{i}'] = s[i * 4 + 2] >> 7
            if i < 2: c[f'mode{i}'] = s[i * 4] >> 7; c[f'duty{i}'] = s[i * 4] >> 4 & 7; c[f'vol{i}'] = s[i * 4] & 15
        c['vol2'] = s[8] & 63


class Mapper18:
    def fields(m): return W('prg0,prg1,prg2,' + names('chr', 8) + ':8 mirroring:2 irq_ack:1 irq_enable:4 latch,counter:16 ram_enable:2 irq:1')
    def to_fcs(c):
        c.irq = c['irq']; e, n = c['irq_enable'], c['counter']
        if e & 14 and e & 1: n &= 15 if e & 8 else 255 if e & 4 else 4095       # FCEUX has no shorter counters
        return [('PREG', c.many('prg', 3) + b'\xff'), ('CREG', c.many('chr', 8)), ('MIRR', b(c['mirroring'])), ('IRQA', b(e & 1)),
                ('IRQC', le(n, 4)), ('IRQL', le(c['latch'], 4))]
    def to_ss1(c):
        c.set_many('prg', c.f('PREG', 4)[:3]); c.set_many('chr', c.f('CREG', 8)); c['mirroring'] = c.f('MIRR') & 3; c['irq_enable'] = c.f('IRQA') & 1
        c['counter'] = c.n('IRQC', 4) & 0xffff; c['latch'] = c.n('IRQL', 4) & 0xffff; c['ram_enable'] = 3; c['irq'] = c.irq


class Mapper16:                             # 16, 153, 159. The EEPROM is in the cartridge RAM
    def fields(m): return W('outer:1 prg:4 ' + names('chr', 8) + ':8 mirroring:2 counter,latch:16 irq_up,irq_enable,irq,scl,sda:1 '
                            'e_state:3 e_found,e_24c01:1 e_command:10 e_address:8 e_data:9 e_scl,e_sda,e_out,e_read,e_write:1')
    def big(c): return c.mapper == 153 or c.rom[4] == 32                        # with RAM instead of the EEPROM
    def to_fcs(c):
        c.irq = c['irq']; big = Mapper16.big(c); reload = c.mapper == 159 or big or c.submapper == 5
        x = b(c['outer']) * 8 if big else c.many('chr', 8)
        out = [('REGS', x + b(c['prg'], c['mirroring'], 0, 0, 0, c['sda'] << 6 | c['scl'] << 5, 0, 0)), ('IRQA', b(c['irq_enable'])),
               ('IRQC', le(c['counter'], 2)), ('IRQL', le(c['latch' if reload else 'counter'], 2))]
        if big: return out
        if c['e_state']: c.notes.append('The game was using its EEPROM at that moment. The transfer is lost')
        return out + [('DATA', c.st['cartram'][:128 if c.mapper == 159 else 256])] + [(n, b(v)) for n, v in (
            ('ADDR', 0), ('WORD', 0), ('LATC', 0), ('BITC', 0), ('SDA', c['sda']), ('SCL', c['scl']), ('OUT', c['e_out']), ('STAT', 0))]
    def to_ss1(c):
        v, big = c.f('REGS', 16), Mapper16.big(c)
        if big: c['outer'] = v[0] & 1
        else: c.set_many('chr', v[:8])
        c['prg'] = v[8] & 15; c['mirroring'] = v[9] & 3; c['irq_enable'] = c.f('IRQA') & 1; c['irq'] = c.irq
        c['latch'] = c.n('IRQL', 2); c['counter'] = c.n('IRQC' if c['irq_enable'] or c.mapper == 159 or big else 'IRQL', 2)
        if big: c['scl'] = v[13] >> 5 & 1; c['sda'] = v[13] >> 6 & 1; c['scl'] = 1; return
        c['scl'] = c['e_scl'] = c.f('SCL') & 1; c['sda'] = c['e_sda'] = c.f('SDA') & 1; c['e_out'] = c.f('OUT') & 1
        if c.f('STAT'): c.notes.append('The game was using its EEPROM at that moment. The transfer is lost')
        c.st['cartram'] = c.f('DATA', 128 if c.mapper == 159 else 256).ljust(8192, b'\xff')


class N163:                                 # 19. 210 is the same without the sound
    def fields(m):
        return W('chr_en:2 prg0,prg1,prg2:6 ' + names('chr', 12) + ':8 mirroring:2 timeout:1 counter:16' + (' disabled,do_inc,autoinc:1 ram_address:7' if m == 19 else ''))
    def to_fcs(c):
        x = c.many('chr', 12); c.irq = c['timeout']
        out = [('PRG', c.many('prg', 3)), ('CHR', x[:8]), ('NTA', x[8:]), ('GORF', b(c['chr_en'] << 6)), ('GORK', b(c['mirroring'] if c.mapper == 210 else 0))]
        if c.mapper == 210: return out + [('DOPO', b(0))]
        if c['counter'] >> 15: c.notes.append('FCEUX does not store the interrupt counter of this chip: its first interrupt comes at a wrong time')
        return out + [('DOPO', b(c['autoinc'] << 7 | c['ram_address'])), ('IRAM', c.st['region'])]
    def to_ss1(c):
        c.set_many('prg', c.f('PRG', 3), 63); c.set_many('chr', c.f('CHR', 8) + c.f('NTA', 4)); c['chr_en'] = c.f('GORF') >> 6; c['timeout'] = c.irq
        c['mirroring'] = c.f('GORK') & 3 if c.mapper == 210 else 1 if c.vertical else 2
        if c.mapper == 210: return
        v = c.f('DOPO'); c['autoinc'] = v >> 7; c['ram_address'] = v & 127; c.st['region'] = c.f('IRAM', 128)
        c.notes.append('FCEUX does not store the interrupt counter of this chip. It is off until the game sets it')


class MMC5:
    CHR = 'chr0,chr1,chr2,chr3,chr4,chr5,chr6,chr7,chr8,chr9,chr10,chr11'
    def fields(m):
        length = ''.join(f' {q}halt:1 {q}len,{q}len_next:8 {q}on_1,{q}clear,{q}on:1' for q in ('s0_', 's1_'))
        return W('prg_mode,chr_mode:2 protect1,protect2:1 ram_mode:2 mirroring,fill_tile:8 fill_attr:2 ram_bank:3 prg0,prg1,prg2:8 prg3:7 ' + MMC5.CHR +
                 ':10 chr_hi:2 chr_last:1 split_tile:5 split_on,split_side:1 split_scroll,split_bank,irq_line:8 irq_enable:1 mul0,mul1:8 sprite16:1 '
                 'last_line,irq:1 last_in_split:1 tile:6 vscroll:8 last_attr,last_vram:8 last_read:1 '
                 's_enabled,s_enabled_1:5' + length + ' s_f_irq,s_f_irq_buf,s_f_mode_2,s_f_mode,s_f_irq_off,s_f_reset_2,s_f_w1,s_f_w2:1 s_f_pos:15 s_odd:1')
    def to_fcs(c):
        region = c.st['region']; ram = region[1024:]; x = [c[f'chr{i}'] for i in range(12)]; c.irq = c['irq'] and c['irq_enable']
        one = lambda **v: [(n, b(x)) for n, x in v.items()]
        return [('PRGB', b(c['prg0'], c['prg1'], c['prg2'], c['prg3'] | 128)), ('CHRA', struct.pack('<8H', *x[:8])), ('CHRB', struct.pack('<4H', *x[8:])),
                ('WRME', b(c['protect1'] * 2, c['protect2'])), ('MUL2', b(c['mul0'], c['mul1'])), ('ERAM', region[:1024]), ('5130', b(c['chr_hi'])),
                # FCEUX knows how much RAM each game has, and takes the one with the right size
                ('WRAM', ram[:8192]), ('WRAM', ram[:8192] + ram[32768:40960]), ('WRAM', ram[:32768]), ('WRAM', ram),
                ('SDW0', bytes(2)), ('SDW1', bytes(2)), ('SDEV', bytes(2))] + one(
                WRMP=c['ram_bank'], ABMD=c['chr_last'], IRQS=c['irq_line'], IRQE=c['irq_enable'] << 7, CHRM=c['ram_mode'], NTAM=c['mirroring'],
                NTFL=c['fill_tile'], ATFL=c['fill_attr'], IRQR=c['irq'] << 7, LCTR=0, PSIZ=c['prg_mode'], VSIZ=c['chr_mode'],
                SPLM=c['split_on'] << 7 | c['split_side'] << 6 | c['split_tile'], SPLS=c['split_scroll'] >> 3, SPLP=c['split_bank'] & 63,
                SDEN=c['s_enabled'] & 3, SDRU=c['s0_on'] | c['s1_on'] << 1, SDRW=0, SDRC=0)
    def to_ss1(c):
        p, e, m, s = c.f('PRGB', 4), c.f('WRME', 2), c.f('MUL2', 2), c.f('SPLM')
        c['prg0'], c['prg1'], c['prg2'], c['prg3'] = p[0], p[1], p[2], p[3] & 127
        c.set_many('chr', struct.unpack('<12H', c.f('CHRA', 16) + c.f('CHRB', 8)), 1023)
        c['protect1'] = e[0] & 3 == 2; c['protect2'] = e[1] & 3 == 1; c['mul0'], c['mul1'] = m; c['chr_hi'] = c.f('5130') & 3
        c['ram_bank'] = c.f('WRMP') & 7; c['chr_last'] = c.f('ABMD') & 1; c['irq_line'] = c.f('IRQS'); c['irq_enable'] = c.f('IRQE') >> 7
        c['ram_mode'] = c.f('CHRM') & 3; c['mirroring'] = c.f('NTAM'); c['fill_tile'] = c.f('NTFL'); c['fill_attr'] = c.f('ATFL') & 3
        c['prg_mode'] = c.f('PSIZ') & 3; c['chr_mode'] = c.f('VSIZ') & 3; c['irq'] = c.f('IRQR') >> 7; c['sprite16'] = c.r['obj_size']
        c['split_on'] = s >> 7; c['split_side'] = s >> 6 & 1; c['split_tile'] = s & 31; c['split_scroll'] = c['vscroll'] = c.f('SPLS') << 3 & 255
        c['split_bank'] = c.f('SPLP'); c['s_enabled'] = c['s_enabled_1'] = c.f('SDEN') & 3; c['s_f_pos'] = 32767
        for i in 0, 1:
            on = c.f('SDRU') >> i & 1; q = f's{i}_'
            if on: c[q + 'halt'] = c[q + 'on'] = c[q + 'on_1'] = 1; c[q + 'len'] = c[q + 'len_next'] = 1
        ram = next((v for v in [c.fcs.get((16, 'WRAM'), b'')] if len(v) in (0, 8192, 16384, 32768, 65536)), b'')
        k = len(ram)
        if k == 8192: ram = ram * 4 + bytes(32768)
        elif k == 16384: ram = ram[:8192] * 4 + ram[8192:] * 4
        c.st['region'] = c.f('ERAM', 1024) + ram.ljust(65536, b'\0'); c.st['cartram'] = c.st['region'][1024:1024 + 8192]


class JYCompany:                            # 90, 209, 211
    def fields(m):
        return W('prg0,prg1,prg2,prg3:7 ' + names('chr', 8) + ',nt0,nt1,nt2,nt3:13 outer:8 ppu_conf:2 bank_mode:8 mirroring:4 mul_start:1 '
                 'mul0,mul1,accum,test:8 old_a12,irq_enable,irq,irq_en,irq_dis:1 prescaler,counter,xor,irq_mode:8 '
                 'p_shift,p_product:16 p_bit:9 latch1,latch0:1')
    def to_fcs(c):
        c.irq = c['irq'] and c['irq_enable']; x = [c[f'chr{i}'] for i in range(8)]
        c.notes.append('FCEUX stores only half of the picture banks of this chip. Parts of the picture may be wrong until the game sets them')
        return [('IRQM', b(c['irq_mode'])), ('IRQP', b(c['prescaler'])), ('IRQR', b(0)), ('IRQC', b(c['counter'])), ('IRQX', b(c['xor'])),
                ('IRQA', b(c['irq_enable'])), ('MUL', b(c['mul0'], c['mul1'])), ('REGI', b(c['test'])),
                ('TKCO', b(c['bank_mode'], c['mirroring'] | (c['ppu_conf'] >> 1) << 7, c['ppu_conf'] << 6, c['outer'])), ('PRGB', c.many('prg', 4)),
                ('CLTC', b(c['latch0'] << 1, 4 | c['latch1'] << 1)), ('CHRL', bytes(v & 255 for v in x[:4])), ('CHRH', bytes(v >> 8 for v in x)),
                *((f'NMS{i}', le(c[f'nt{i}'], 2)) for i in range(4)), ('TEKR', b(0))]
    def to_ss1(c):
        lo, hi, t, p, l = c.f('CHRL', 4) + bytes(4), c.f('CHRH', 8), c.f('TKCO', 4), c.f('PRGB', 4), c.f('CLTC', 2)
        c.set_many('chr', [v | h << 8 for v, h in zip(lo, hi)], 8191); c.set_many('prg', p, 127); c.set_many('nt', [c.n(f'NMS{i}', 2) for i in range(4)], 8191)
        c['bank_mode'], c['mirroring'], c['ppu_conf'], c['outer'] = t[0], t[1] & 15, t[2] >> 6, t[3]
        c['irq_mode'] = c.f('IRQM'); c['prescaler'] = c.f('IRQP'); c['counter'] = c.f('IRQC'); c['xor'] = c.f('IRQX'); c['irq_enable'] = c.f('IRQA') & 1
        m = c.f('MUL', 2); c['mul0'], c['mul1'] = m; c['p_product'] = m[0] * m[1]; c['p_bit'] = 256; c['test'] = c.f('REGI'); c['irq'] = c.irq
        c['latch0'] = l[0] >> 1 & 1; c['latch1'] = l[1] >> 1 & 1; c['old_a12'] = c.a12()
        c.notes.append('FCEUX stores only half of the picture banks of this chip. Parts of the picture may be wrong until the game sets them')


CHIPS = {0: Nothing, 5: MMC5, 13: Mapper13, 18: Mapper18, 34: Mapper34, 64: Rambo1, 68: Mapper68, 69: Mapper69, 75: VRC1, 91: Mapper91, 228: Mapper228}
for chip, mappers in ((Mapper28, (2, 3, 7, 94, 97, 180, 185)), (MMC1, (1, 155, 171)), (MMC2, (9, 10)), (MMC3Block, (37, 47, 205)),
                      (MMC3, (4, 33, 48, 74, 76, 80, 82, 88, 95, 112, 118, 119, 154, 191, 192, 194, 195, 206, 207)),
                      (Mapper66, (11, 38, 46, 66, 86, 87, 101, 140, 145, 149)), (Mapper71, (71, 232)), (Mapper79, (79, 113, 133, 146, 148)),
                      (Mapper225, (225, 255)), (VRC24, (21, 22, 23, 25)), (VRC6, (24, 26)), (Mapper16, (16, 153, 159)), (N163, (19, 210)),
                      (JYCompany, (90, 209, 211))):
    for m in mappers: CHIPS[m] = chip


def with_mmc6(rom):
    """StarTropics 1 and 2 with the usual header that only says "mapper 4": corrected, as nes_fix_header() in firmware.c does it"""
    nes2 = rom[7] & 0xc == 8; dirty = not nes2 and (rom[9] & 0xfe or any(rom[10:16])); at = 16 + rom[4] * 16384 - 27
    if rom[6] >> 4 | (0 if dirty else rom[7] & 0xf0) != 4 or nes2 and rom[8] >> 4 or rom[6] & 4 or not rom[4] or rom[at:at + 11] != b'STARTROPICS': return rom
    return rom[:6] + bytes([rom[6] | 2]) + (b'\x08\x10\0\x40\0\0\0\0\0' if not nes2 else rom[7:8] + b'\x10' + rom[9:16]) + rom[16:]


def chip(rom, mapper):
    """The class for this game, or None"""
    rom = with_mmc6(rom)
    if mapper == 4 and rom[7] & 0xc == 8 and rom[8] >> 4 == 1: return MMC6
    return CHIPS.get(mapper)


def region(mapper, four_screen):
    """Bytes of memory that only some mappers have, as nes_state_regions() in firmware.c"""
    if mapper == 5: return 1024 + 65536
    if mapper == 19: return 128
    if mapper == 13: return 16384
    if mapper in MMC3.CHR_RAM: return 8192
    return 8192 if four_screen and CHIPS.get(mapper) in (MMC3, MMC3Block) and mapper != 205 else 0
