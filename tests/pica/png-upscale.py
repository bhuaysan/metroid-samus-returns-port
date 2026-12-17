#!/usr/bin/env python3
"""Is <big.png> <small.png> taken up nearest? Pixel (X, Y) of a W x H big image must be pixel
(floor((X + 0.5) w / W), floor((Y + 0.5) h / H)) of the w x h small one - the rule of the load into
a scaled buffer (runtime/pica/replay/targets.cpp, upscale()), in integers (2X + 1) w / (2W). Reads
the PNGs of our own kind (8-bit RGBA, filter 0 on every row; png.h) on its own.

Usage: python3 tests/pica/png-upscale.py <small.png> <big.png>
  prints "png-upscale: SAME <W>x<H> from <w>x<h>" (exit 0), else the first pixel that differs and
  how many do (exit 1)
"""
import struct
import sys
import zlib


def read(path):
    data = open(path, "rb").read()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        sys.exit("png-upscale: %s is not a PNG" % path)
    at, idat, width, height = 8, b"", 0, 0
    while at < len(data):
        size, kind = struct.unpack(">I4s", data[at:at + 8])
        body = data[at + 8:at + 8 + size]
        if kind == b"IHDR":
            width, height, depth, colour = struct.unpack(">IIBB", body[:10])
            if depth != 8 or colour != 6:
                sys.exit("png-upscale: %s is not 8-bit RGBA" % path)
        elif kind == b"IDAT":
            idat += body
        at += 12 + size
    raw = zlib.decompress(idat)
    stride = 1 + 4 * width
    rows = []
    for y in range(height):
        row = raw[y * stride:(y + 1) * stride]
        if row[0] != 0:
            sys.exit("png-upscale: %s has a row with filter %d" % (path, row[0]))
        rows.append(row[1:])
    return width, height, rows


def main():
    w, h, small = read(sys.argv[1])
    bw, bh, big = read(sys.argv[2])
    if bw < w or bh < h:
        sys.exit("png-upscale: %dx%d is smaller than %dx%d" % (bw, bh, w, h))
    bad, first = 0, None
    for y in range(bh):
        sy = (2 * y + 1) * h // (2 * bh)
        for x in range(bw):
            sx = (2 * x + 1) * w // (2 * bw)
            got = big[y][4 * x:4 * x + 3]
            want = small[sy][4 * sx:4 * sx + 3]
            if got != want:
                bad += 1
                if first is None:
                    first = (x, y, got.hex(), want.hex())
    if bad:
        print("png-upscale: DIFFER %d pixels; first (%d, %d) %s, want %s" % ((bad,) + first))
        sys.exit(1)
    print("png-upscale: SAME %dx%d from %dx%d" % (bw, bh, w, h))


if __name__ == "__main__":
    main()
