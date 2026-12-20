#!/usr/bin/env python3
"""Read a capture recording (PICACAP/PICAIDX version 1, frame records "FRAM") and check it.

  capture-check.py DIR               the format: both headers, the index, every frame record
                                     and every record's type and size
  capture-check.py DIR --synthetic   and every field against the synthetic capture below
  capture-check.py DIR --fbload      and the FBLOAD records of tests/guest/f_capture_fbload.c

Prints "CAPTURE CHECK: PASS <n> frames, <m> records" (exit 0) or "CAPTURE CHECK: FAIL <reason>"
(exit 1). Our own reader of the capture format; it holds no game data.
"""
import os
import struct
import sys

GX, LIST, MEMORY, FBINFO, FBLOAD = 1, 2, 3, 4, 5
NAMES = {GX: 'GX', LIST: 'LIST', MEMORY: 'MEMORY', FBINFO: 'FBINFO', FBLOAD: 'FBLOAD'}


class Bad(Exception):
    pass


def u32(data, at):
    if at + 4 > len(data):
        raise Bad('read past the end at 0x%x' % at)
    return struct.unpack_from('<I', data, at)[0]


def parse(directory):
    """[(frame, [(type, fields...), ...]), ...] in file order; raises Bad on any format error."""
    data = open(os.path.join(directory, 'capture.bin'), 'rb').read()
    index = open(os.path.join(directory, 'index.bin'), 'rb').read()
    if len(data) < 16 or data[:8] != b'PICACAP\0' or u32(data, 8) != 1 or u32(data, 12) != 16:
        raise Bad('capture.bin header is not "PICACAP", version 1, first frame at 16')
    if len(index) < 16 or index[:8] != b'PICAIDX\0' or u32(index, 8) != 1 or u32(index, 12) != 16:
        raise Bad('index.bin header is not "PICAIDX", version 1, 16 bytes per entry')
    if (len(index) - 16) % 16 != 0:
        raise Bad('index.bin is not a whole number of entries')
    frames, at = [], 16
    for k in range((len(index) - 16) // 16):
        frame, size, low, high = struct.unpack_from('<4I', index, 16 + 16 * k)
        where = 'frame %d' % k
        if frame != k:
            raise Bad('index entry %d names frame %d' % (k, frame))
        if (high << 32 | low) != at:
            raise Bad('%s: index offset 0x%x, the previous frame ends at 0x%x' % (where, high << 32 | low, at))
        if size < 16 or at + size > len(data):
            raise Bad('%s: %d bytes do not fit in capture.bin' % (where, size))
        if u32(data, at) != 0x4D415246 or u32(data, at + 4) != frame or u32(data, at + 8) != size:
            raise Bad('%s: frame header is not "FRAM", %d, %d bytes' % (where, frame, size))
        count, records, p, end = u32(data, at + 12), [], at + 16, at + size
        while p < end:
            kind, rsize = u32(data, p), u32(data, p + 4)
            name = '%s record %d' % (where, len(records))
            if rsize < 8 or rsize % 4 != 0 or p + rsize > end:
                raise Bad('%s: size %d' % (name, rsize))
            body = data[p + 8:p + rsize]
            if kind == GX:
                if rsize != 40:
                    raise Bad('%s: GX of %d bytes' % (name, rsize))
                records.append((GX, struct.unpack('<8I', body)))
            elif kind in (LIST, MEMORY):
                if rsize < 16:
                    raise Bad('%s: %s of %d bytes' % (name, NAMES[kind], rsize))
                addr, n = struct.unpack_from('<2I', body)
                pad = (4 - n % 4) % 4
                if rsize != 16 + n + pad or (kind == LIST and (n == 0 or n % 8 != 0)):
                    raise Bad('%s: %s size %d holds %d bytes' % (name, NAMES[kind], rsize, n))
                if body[8 + n:] != bytes(pad):
                    raise Bad('%s: padding is not zero' % name)
                records.append((kind, addr, bytes(body[8:8 + n])))
            elif kind in (FBINFO, FBLOAD):
                if rsize != 8 + 0x80:
                    raise Bad('%s: %s of %d bytes' % (name, NAMES[kind], rsize))
                records.append((kind, bytes(body)))
            else:
                raise Bad('%s: unknown type %d' % (name, kind))
            p += rsize
        if len(records) != count:
            raise Bad('%s: header says %d records, it holds %d' % (where, count, len(records)))
        if not records or records[-1][0] != FBINFO:
            raise Bad('%s: does not end with an FBINFO record' % where)
        frames.append((frame, records))
        at += size
    if at != len(data):
        raise Bad('capture.bin has %d bytes after the last indexed frame' % (len(data) - at))
    if not frames:
        raise Bad('no frame was recorded')
    return frames


def synthetic():
    """The synthetic capture's expected records: VRAM at 0x1F000000, this title's linear heap at
    0x30000000 (docs/titles/msr.md section 4), record by record in the format's order."""
    L, V = 0x30000000, 0x1F000000
    mem = lambda a, b: bytes((i * 7 + 1) & 0xFF for i in range(a, b))
    words = lambda *w: struct.pack('<%dI' % len(w), *w)
    list_a = words(0x00000001, 0x000F0080, 0x12345678, 0x000F0010)
    list_b = words(*[0xB0000000 | i for i in range(8)])
    fb_a = words(*[0xFB000000 | i for i in range(32)])
    fb_b = words(*[0xFB100000 | i for i in range(32)])
    dim = 16 << 16 | 64
    # The linear heap (0x2000 bytes) at the first GX command that reads memory: none of it is
    # recorded yet but the flushed 0x80-0xA0, and byte 0x80 changed after that flush, so every
    # 32-byte block differs from what the recording holds and the whole heap is one record.
    heap = bytearray(mem(0, 0x2000))
    heap[0x80] = 0
    heap[0x100:0x110] = list_a
    # Changed after frame 0's request, recorded at frame 1's list, block by block (32 bytes):
    # bytes 0, 0x40 and 0x100 and the unflushed VERTS at 0x400-0x43B.
    later = bytearray(heap)
    later[0] = later[0x40] = 0
    later[0x100:0x104] = words(0xDEAD)
    later[0x400:0x43C] = bytes(0xC0 + i for i in range(0x3C))
    return [
        (0, [(MEMORY, L + 0x80, mem(0x80, 0xA1)),                       # FlushDataCache
             (MEMORY, L, bytes(heap)),                                  # changed since recorded
             (GX, (0x01000100, L, V + 0x100, 0x40, 0, 0, 0, 1)),         # RequestDMA
             (MEMORY, V + 0x100, mem(0, 0x40)),                         #   what landed in VRAM
             (GX, (0x01000105, L + 0x100, 0x10, L + 0x40, 6, 0, 0, 0)),  # FlushCacheRegions
             (MEMORY, L + 0x100, list_a),                               #   region 0
             (MEMORY, L + 0x40, mem(0x40, 0x46)),                       #   region 1
             (GX, (0x01000101, L + 0x100, 0x10, 0, 0, 0, 0, 1)),         # ProcessCommandList
             (LIST, L + 0x100, list_a),
             (GX, (0x01000103, V, L + 0x1000, dim, dim, 0x1000, 0, 0)),  # DisplayTransfer
             (FBINFO, fb_a),                                            #   what GSP would load
             (FBINFO, fb_a)]),                                          # the frame's end
        (1, [(GX, (0x01000105, L + 0x200, 0x20, 0, 0, 0, 0, 0)),
             (MEMORY, L + 0x200, list_b),
             (MEMORY, L, bytes(later[0:0x20])),                         # changed since recorded
             (MEMORY, L + 0x40, bytes(later[0x40:0x60])),
             (MEMORY, L + 0x100, bytes(later[0x100:0x120])),
             (MEMORY, L + 0x400, bytes(later[0x400:0x440])),            #   VERTS, second contents
             (GX, (0x01000101, L + 0x200, 0x20, 0, 0, 0, 0, 0)),
             (LIST, L + 0x200, list_b),
             (GX, (0x01000104, V + 0x200, L + 0x1800, 0x200, 0x10002, 0x10001, 0xC, 0)),  # TextureCopy
             (FBINFO, fb_b),                                            #   what GSP would load
             (FBINFO, fb_b)]),
        (2, [(FBINFO, fb_b)]),
        (3, [(FBINFO, fb_b)]),
    ]


def show(record):
    kind = record[0]
    if kind == GX:
        return 'GX ' + ' '.join('%08x' % w for w in record[1])
    if kind in (LIST, MEMORY):
        return '%s 0x%08x+0x%x %s' % (NAMES[kind], record[1], len(record[2]), record[2][:16].hex())
    return NAMES[kind] + ' ' + record[1][:16].hex()


def fbload(frames):
    """tests/guest/f_capture_fbload.c: pair 1 loads the top screen (flag set in the FBLOAD, clear
    in the frame's closing FBINFO, the rest equal), pair 2 the bottom one; no other FBLOAD."""
    loads = [(f, k) for f, records in frames for k, r in enumerate(records) if r[0] == FBLOAD]
    if [f for f, _ in loads] != [0, 1]:
        raise Bad('FBLOAD records in frames %s, want one in frame 0 and one in frame 1' %
                  [f for f, _ in loads])
    for (f, k), screen in zip(loads, (0, 1)):
        records = frames[f][1]
        load, end = records[k][1], records[-1][1]
        if k != len(records) - 2 or records[-1][0] != FBINFO:
            raise Bad('frame %d: the FBLOAD is not just before the closing FBINFO' % f)
        flags = (load[1] & 1, load[0x41] & 1)
        if flags != ((1, 0) if screen == 0 else (0, 1)):
            raise Bad('frame %d: FBLOAD flags top %d bottom %d' % ((f,) + flags))
        want = bytearray(load)
        want[0x40 * screen + 1] = 0
        if bytes(want) != end:
            raise Bad('frame %d: the closing FBINFO is not the FBLOAD with the flag cleared' % f)


def compare(got, want):
    if len(got) != len(want):
        raise Bad('%d frames recorded, %d sent' % (len(got), len(want)))
    for (frame, records), (_, expected) in zip(got, want):
        for k in range(max(len(records), len(expected))):
            a = records[k] if k < len(records) else None
            b = expected[k] if k < len(expected) else None
            if a != b:
                raise Bad('frame %d record %d: recorded %s, sent %s' %
                          (frame, k, show(a) if a else 'nothing', show(b) if b else 'nothing'))


def main(argv):
    if len(argv) not in (2, 3) or (len(argv) == 3 and argv[2] not in ('--synthetic', '--fbload')):
        print('usage: capture-check.py DIR [--synthetic | --fbload]', file=sys.stderr)
        return 2
    try:
        frames = parse(argv[1])
        if len(argv) == 3 and argv[2] == '--synthetic':
            compare(frames, synthetic())
        if len(argv) == 3 and argv[2] == '--fbload':
            fbload(frames)
    except (Bad, OSError) as e:
        print('CAPTURE CHECK: FAIL %s' % e)
        return 1
    print('CAPTURE CHECK: PASS %d frames, %d records' % (len(frames), sum(len(r) for _, r in frames)))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
