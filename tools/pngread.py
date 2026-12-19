"""A small PNG reader and writer on Python's standard library only (zlib, struct).

read_rgb(path) -> (width, height, rows): rows[y] is a bytes of width*3 (R, G, B per pixel).
Reads non-interlaced, 8-bit RGB / RGBA / gray / gray+alpha, and 1-8 bit gray and palette images
(screenshots come as 1-bit, palette, gray and RGB files); alpha is ignored. The
unfilter loop is unfilter() below, shared with app/screen-check.py (which reads 8-bit RGB/RGBA
only and imports it from here). write_rgb(path, width, height, rows) writes 8-bit RGB (tests).
"""
import struct
import zlib

_SIG = b'\x89PNG\r\n\x1a\n'


def unfilter(raw, h, stride, bpp, path='PNG'):
    """Undo the PNG scanline filters (spec section 9): raw is the inflated IDAT data, h rows of one
    filter byte and stride bytes; bpp is the bytes per pixel the filters step by (1 below 8 bits).
    Returns the h rows as bytearrays of stride bytes. The one implementation of the loop; the
    caller has checked len(raw) >= h * (stride + 1)."""
    rows, prev = [], bytearray(stride)
    for y in range(h):
        f = raw[y * (stride + 1)]
        line = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride):
            a = line[i - bpp] if i >= bpp else 0
            b = prev[i]
            c = prev[i - bpp] if i >= bpp else 0
            if f == 1:
                line[i] = (line[i] + a) & 0xFF
            elif f == 2:
                line[i] = (line[i] + b) & 0xFF
            elif f == 3:
                line[i] = (line[i] + (a + b) // 2) & 0xFF
            elif f == 4:
                pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
                line[i] = (line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 0xFF
            elif f != 0:
                raise ValueError(path + ': bad filter type')
        rows.append(line)
        prev = line
    return rows


def read_rgb(path):
    data = open(path, 'rb').read()
    if data[:8] != _SIG:
        raise ValueError(path + ': not a PNG')
    p, idat, hdr, plte = 8, [], None, None
    while p + 8 <= len(data):
        n, kind = struct.unpack_from('>I4s', data, p)
        body = data[p + 8:p + 8 + n]
        if kind == b'IHDR':
            hdr = struct.unpack('>IIBBBBB', body)
        elif kind == b'PLTE':
            plte = body
        elif kind == b'IDAT':
            idat.append(body)
        elif kind == b'IEND':
            break
        p += 12 + n
    if hdr is None or not idat:
        raise ValueError(path + ': no image data')
    w, h, depth, colour, _, _, interlace = hdr
    chans = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}.get(colour)
    if interlace != 0 or chans is None or depth not in (1, 2, 4, 8) or (depth != 8 and colour not in (0, 3)):
        raise ValueError(path + ': unsupported PNG (interlaced, 16-bit, or an odd colour type)')
    if colour == 3 and plte is None:
        raise ValueError(path + ': palette image without PLTE')
    bpp = max(1, chans * depth // 8)  # bytes per pixel for the filters (1 below 8 bits)
    stride = (w * chans * depth + 7) // 8
    raw = zlib.decompress(b''.join(idat))
    if len(raw) < h * (stride + 1):
        raise ValueError(path + ': truncated image data')
    out = []
    for line in unfilter(raw, h, stride, bpp, path):
        row = bytearray(w * 3)
        for x in range(w):
            if depth == 8:
                px = line[x * chans:(x + 1) * chans]
                if colour in (0, 4):
                    rgb = (px[0], px[0], px[0])
                elif colour == 3:
                    rgb = plte[px[0] * 3:px[0] * 3 + 3]
                else:
                    rgb = px[0:3]
            else:
                v = (line[x * depth // 8] >> (8 - depth - (x * depth) % 8)) & ((1 << depth) - 1)
                if colour == 3:
                    rgb = plte[v * 3:v * 3 + 3]
                else:
                    g = v * 255 // ((1 << depth) - 1)
                    rgb = (g, g, g)
            if len(rgb) != 3:
                raise ValueError(path + ': palette index out of range')
            row[x * 3:x * 3 + 3] = bytes(rgb)
        out.append(bytes(row))
    return w, h, out


def write_rgb(path, w, h, rows):
    def chunk(kind, body):
        return struct.pack('>I', len(body)) + kind + body + struct.pack('>I', zlib.crc32(kind + body) & 0xFFFFFFFF)
    raw = b''.join(b'\x00' + bytes(rows[y]) for y in range(h))
    with open(path, 'wb') as f:
        f.write(_SIG + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0)) +
                chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b''))
