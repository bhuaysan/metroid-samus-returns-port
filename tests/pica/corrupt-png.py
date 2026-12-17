#!/usr/bin/env python3
"""Damage one checksum of a PNG that tests/pica/make-png.py wrote, for pica-replay's tests:
the reader's chunk CRC and Adler-32 checks.

  corrupt-png.py IN OUT KIND

KIND is crc-ihdr, crc-idat or crc-iend (one bit of that chunk's CRC flipped, its data untouched)
or adler (one bit of the zlib stream's Adler-32 flipped and the IDAT chunk's own CRC made right
again, so that only the Adler-32 is wrong), or adler-high (the same, in the first byte of the
Adler-32, which a comparison of its low 16 bits would not see). Written with Python's zlib, apart from
runtime/pica/replay/png.cpp. No game data.
"""
import struct
import sys
import zlib

src, out, kind = sys.argv[1:4]
data = open(src, 'rb').read()
sig, at, chunks = data[:8], 8, []
while at < len(data):
    n = struct.unpack_from('>I', data, at)[0]
    chunks.append([data[at + 4:at + 8], bytearray(data[at + 8:at + 8 + n])])
    at += 12 + n


def pack(kind_, body, bad_crc=False):
    crc = zlib.crc32(kind_ + bytes(body))
    return struct.pack('>I', len(body)) + kind_ + bytes(body) + struct.pack('>I', crc ^ (1 if bad_crc else 0))


target = {'crc-ihdr': b'IHDR', 'crc-idat': b'IDAT', 'crc-iend': b'IEND', 'adler': b'IDAT', 'adler-high': b'IDAT'}[kind]
result = bytearray(sig)
for name, body in chunks:
    if name == target and kind == 'adler':
        body[-1] ^= 1  # the last byte of the zlib stream is the Adler-32's last byte
    if name == target and kind == 'adler-high':
        body[-4] ^= 0x80  # its first byte, the most significant of the big-endian word
    result += pack(name, body, bad_crc=(name == target and not kind.startswith('adler')))
open(out, 'wb').write(result)
