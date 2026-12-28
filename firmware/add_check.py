#!/usr/bin/env python3
"""add_check.py firmware.bin "14 c2073ab": adds 32 bytes to the end of the firmware, called by the Makefile

"Update Loader Firmware" in the Setup menu uses them to see that a file is a complete firmware (firmware_end_t in firmware.c):
"NESTANGF", 16 bytes build tag, size of the whole file, CRC-32 of everything before it.
"""
import struct, sys, zlib
with open(sys.argv[1], 'rb') as f: data = f.read()
data += bytes(-len(data) % 4)
data += b'NESTANGF' + sys.argv[2].encode()[:16].ljust(16, b'\0') + struct.pack('<I', len(data) + 32)
data += struct.pack('<I', zlib.crc32(data))
if len(data) > 0x40000: sys.exit('The firmware is too large, the FPGA copies only 256 KB')
with open(sys.argv[1], 'wb') as f: f.write(data)
