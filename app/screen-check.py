#!/usr/bin/env python3
"""Does a device screenshot show the image the host renders, where the app says?

  screen-check.py <screencap.png> <host.png> <x> <y> <tolerance> [<edge-pixels>]
                  [--size <w>x<h>]

<screencap.png> is `adb exec-out screencap -p -d <id>` of one display; <host.png> the same
frame's screen as pica-live or pica-replay wrote it; (x, y) the top-left corner the app logged
("present display ... at x=.. y=.."). Every pixel of the host image is compared with the
screenshot's pixel there, R, G and B (the screenshot's alpha is the display's): different
rasterizers may differ by <tolerance> per channel, and up to <edge-pixels> pixels (default 0)
may differ by more — their rules for pixels a triangle edge cuts are not the same.
Prints "SCREEN CHECK: PASS max <d>, <n> pixels past the tolerance" or "SCREEN CHECK: FAIL ...".
The app draws each screen at its ship size (app/jni/blit.h: on the RG DS top 640x384, bottom
640x480); --size <w>x<h> names the size the app logged ("... size <w>x<h>"), and the host image
is first scaled to it as the app's blit scales it (sharp, nearest), then compared: screenshot
pixel (dx, dy) takes host pixel (floor((dx + 0.5) * hw / w), floor((dy + 0.5) * hh / h)),
computed in integers, exact. Without --size the host image is compared 1:1.
Reads 8-bit RGB/RGBA PNGs, non-interlaced, with Python's zlib (no outside module); the scanline
unfilter is tools/pngread.py's.
"""
import os
import struct
import sys
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tools'))
import pngread  # noqa: E402  (the one PNG unfilter loop, tools/pngread.py)


def read_png(path):
    data = open(path, 'rb').read()
    if data[:8] != b'\x89PNG\r\n\x1a\n':
        raise ValueError(path + ': not a PNG')
    p, idat, w = 8, b'', None
    while p < len(data):
        n, kind = struct.unpack_from('>I4s', data, p)
        body = data[p + 8:p + 8 + n]
        if kind == b'IHDR':
            w, h, depth, colour, _, _, interlace = struct.unpack('>IIBBBBB', body)
            if depth != 8 or colour not in (2, 6) or interlace != 0:
                raise ValueError(path + ': not 8-bit RGB/RGBA non-interlaced')
            bpp = 3 if colour == 2 else 4
        elif kind == b'IDAT':
            idat += body
        p += 12 + n
    raw = zlib.decompress(idat)
    stride = w * bpp
    if len(raw) < h * (stride + 1):
        raise ValueError(path + ': truncated image data')
    rows = [bytes(r) for r in pngread.unfilter(raw, h, stride, bpp, path)]
    return w, h, bpp, rows


def scale(host, w, h):
    """The host image (w0, h0, bpp, rows) scaled to w x h as the app's blit draws it (blit.h,
    nearest): returns (w, h, 3, rows)."""
    hw, hh, hb, hrows = host
    out = []
    for dy in range(h):
        line = bytearray(w * 3)
        sy = (2 * dy + 1) * hh // (2 * h)
        for dx in range(w):
            sx = (2 * dx + 1) * hw // (2 * w)
            line[dx * 3:dx * 3 + 3] = hrows[sy][sx * hb:sx * hb + 3]
        out.append(bytes(line))
    return w, h, 3, out


def main():
    args, size = [], None
    argv = sys.argv[1:]
    i = 0
    while i < len(argv):
        if argv[i] == '--size' and i + 1 < len(argv):
            ws, _, hs = argv[i + 1].partition('x')
            if not (ws.isdigit() and hs.isdigit()):
                print('SCREEN CHECK: FAIL --size %s is not <w>x<h>' % argv[i + 1])
                return 1
            size = (int(ws), int(hs))
            i += 2
        elif argv[i].startswith('--'):
            print('SCREEN CHECK: FAIL unknown option %s (--size <w>x<h>)' % argv[i])
            return 1
        else:
            args.append(argv[i])
            i += 1
    if len(args) not in (5, 6):
        print('usage: screen-check.py <screencap.png> <host.png> <x> <y> <tolerance> [<edge-pixels>] '
              '[--size <w>x<h>]')
        return 2
    shot, host = read_png(args[0]), read_png(args[1])
    x0, y0, tol = int(args[2]), int(args[3]), int(args[4])
    edges = int(args[5]) if len(args) > 5 else 0
    if size is not None:
        if size[0] <= 0 or size[1] <= 0:
            print('SCREEN CHECK: FAIL --size %dx%d is empty' % size)
            return 1
        host = scale(host, size[0], size[1])
    sw, sh, sb, srows = shot
    hw, hh, hb, hrows = host
    if x0 < 0 or y0 < 0 or x0 + hw > sw or y0 + hh > sh:
        print('SCREEN CHECK: FAIL the host image does not fit the screenshot at %d,%d' % (x0, y0))
        return 1
    worst, past, first = 0, 0, None
    for y in range(hh):
        for x in range(hw):
            d = max(abs(srows[y0 + y][(x0 + x) * sb + c] - hrows[y][x * hb + c]) for c in range(3))
            worst = max(worst, d)
            if d > tol:
                past += 1
                first = first or (x, y)
    ok = past <= edges
    print('SCREEN CHECK: %s max %d, %d pixels past the tolerance %d (allowed %d)%s' %
          ('PASS' if ok else 'FAIL', worst, past, tol, edges,
           '' if first is None else ', first at %d,%d' % first))
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
