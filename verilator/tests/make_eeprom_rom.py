"""Makes a small mapper 16 test ROM that uses the EEPROM of a Bandai cartridge.

It adds 1 to the byte at address 0x20 of the EEPROM (0xff at first, so 0x00 after the first run and 0x01 after
the second), writes 0x5a to 0x10, reads it back, and writes what it read plus 1 (0x5b) to 0x11. Then it stops.
"""


def make_rom(is_24c01):
    c = bytearray([0x78, 0xd8, 0xa2, 0xff, 0x9a])           # sei, cld, set up the stack
    SCL, SDA, RD = 0x20, 0x40, 0x80                         # bits of register 0x800d

    def out(v): c.extend([0xa9, v, 0x8d, 0x0d, 0x80])
    def start(): out(SDA); out(SDA | SCL); out(SCL); out(0)
    def stop(): out(0); out(SCL); out(SDA | SCL)
    def ack(): out(SDA); out(SDA | SCL | RD); out(SDA)

    def byte(v):
        for i in range(8):
            b = SDA if v >> (7 - i) & 1 else 0
            out(b); out(b | SCL); out(b)
        ack()

    def byte_from(zp):                                      # send the byte at this zero page address
        c.extend([0xa5, zp, 0x85, 0x0f])
        for _ in range(8):
            c.extend([0xa9, 0, 0x06, 0x0f, 0x90, 2, 0xa9, 0x40, 0x85, 0x0e, 0x8d, 0x0d, 0x80,
                      0x09, 0x20, 0x8d, 0x0d, 0x80, 0xa5, 0x0e, 0x8d, 0x0d, 0x80])
        ack()

    def read(addr, zp):
        start()
        if is_24c01: byte(addr << 1 | 1)
        else: byte(0xa0); byte(addr); start(); byte(0xa1)
        for _ in range(8):
            out(SDA); out(SDA | SCL | RD)
            c.extend([0xad, 0, 0x60, 0x0a, 0x0a, 0x0a, 0x0a, 0x26, zp])
            out(SDA)
        out(SDA); out(SDA | SCL); out(SDA)                  # no acknowledge
        stop()

    def write(addr, zp):
        start()
        if is_24c01: byte(addr << 1)
        else: byte(0xa0); byte(addr)
        byte_from(zp); stop()

    c.extend([0xa9, 0x5a, 0x85, 0x10])
    read(0x20, 0x12); c.extend([0xe6, 0x12]); write(0x20, 0x12)
    write(0x10, 0x10); read(0x10, 0x11); c.extend([0xe6, 0x11]); write(0x11, 0x11)
    p = 0x8000 + len(c)
    c.extend([0x4c, p & 255, p >> 8])                       # loop forever
    assert len(c) < 0x7ff0
    prg = c.ljust(0x7ffa, b'\xff') + bytes([p & 255, p >> 8, 0, 0x80, p & 255, p >> 8])
    return b'NES\x1a' + bytes([2, 1, 0, 0x10]) + bytes(8) + prg + bytes(8192)
