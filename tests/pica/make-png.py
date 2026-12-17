#!/usr/bin/env python3
"""Write a synthetic 8-bit RGBA PNG for pica-replay's tests: a golden in git comes from content
we made ourselves, never from the game.

  make-png.py OUT WIDTH HEIGHT BASE TOP [--pixel X Y RRGGBBAA] [--compressed]

Every pixel is BASE (RRGGBBAA hex), the top row is TOP, and --pixel sets one more. The image data
is stored uncompressed (zlib level 0), or compressed (level 9) with --compressed, which
pica-replay's reader must refuse. Written with Python's zlib, apart from
runtime/pica/replay/png.cpp, so that a golden does not come from the code it tests.
"""
import argparse
import struct
import zlib

p = argparse.ArgumentParser()
p.add_argument('out')
p.add_argument('width', type=int)
p.add_argument('height', type=int)
p.add_argument('base')
p.add_argument('top')
p.add_argument('--pixel', nargs=3)
p.add_argument('--compressed', action='store_true')
a = p.parse_args()
pixels = [[bytes.fromhex(a.top if y == 0 else a.base)] * a.width for y in range(a.height)]
if a.pixel:
    pixels[int(a.pixel[1])][int(a.pixel[0])] = bytes.fromhex(a.pixel[2])
raw = b''.join(b'\0' + b''.join(row) for row in pixels)  # filter type 0 on every row


def chunk(kind, data):
    return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))


with open(a.out, 'wb') as f:
    f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', a.width, a.height, 8, 6, 0, 0, 0)) +
            chunk(b'IDAT', zlib.compress(raw, 9 if a.compressed else 0)) + chunk(b'IEND', b''))
