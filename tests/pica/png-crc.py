#!/usr/bin/env python3
"""The crc32 of a PNG's RGBA pixels, rows top first, as `pica-replay frames ... digest` prints it
for a screen (runtime/pica/replay/main.cpp). Reads the PNGs of our own kind (8-bit RGBA, filter 0
on every row; png.h) on its own: the IDAT chunks, zlib, one filter byte per row.

Usage: python3 tests/pica/png-crc.py <file.png>   prints the crc32 as 8 upper-case hex digits
"""
import struct
import sys
import zlib


def main():
    data = open(sys.argv[1], "rb").read()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        sys.exit("png-crc: not a PNG")
    at, idat, width, height = 8, b"", 0, 0
    while at < len(data):
        size, kind = struct.unpack(">I4s", data[at:at + 8])
        body = data[at + 8:at + 8 + size]
        if kind == b"IHDR":
            width, height, depth, colour = struct.unpack(">IIBB", body[:10])
            if depth != 8 or colour != 6:
                sys.exit("png-crc: not 8-bit RGBA")
        elif kind == b"IDAT":
            idat += body
        at += 12 + size
    raw = zlib.decompress(idat)
    stride = 1 + 4 * width
    pixels = b""
    for y in range(height):
        row = raw[y * stride:(y + 1) * stride]
        if row[0] != 0:
            sys.exit("png-crc: a row with filter %d" % row[0])
        pixels += row[1:]
    print("%08X" % zlib.crc32(pixels))


if __name__ == "__main__":
    main()
