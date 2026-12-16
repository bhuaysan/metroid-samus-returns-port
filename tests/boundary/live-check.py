#!/usr/bin/env python3
"""The frames pica-live read from the boundary are the frames the same guest run recorded with
--capture, one for one.

  live-check.py <capture-dir> <frames.txt>

frames.txt holds one line "frame <k> bytes <size> crc32 <8 hex>" per frame record the reader
took from a slot, in the order it took them (runtime/pica/replay/live.cpp). The capture's
index.bin and capture.bin (docs/pica-capture.md) give each recorded frame's bytes. Every
recorded frame must appear once, in order, with its own size and CRC-32: a frame lost,
repeated, taken out of order or stale (an older frame's bytes under a newer number) fails.
Prints "LIVE CHECK: PASS <n> frames" or "LIVE CHECK: FAIL <why>" (exit 1).
"""
import struct
import sys
import zlib


def main():
    cap, listing = sys.argv[1], sys.argv[2]
    with open(cap + '/index.bin', 'rb') as f:
        index = f.read()
    with open(cap + '/capture.bin', 'rb') as f:
        data = f.read()
    if index[:8] != b'PICAIDX\0' or data[:8] != b'PICACAP\0':
        return fail('not a version 1 recording')
    want = []
    for k in range((len(index) - 16) // 16):
        frame, size, offset = struct.unpack_from('<IIQ', index, 16 + 16 * k)
        record = data[offset:offset + size]
        if frame != k or len(record) != size:
            return fail('the recording\'s index entry %d is broken' % k)
        want.append('frame %d bytes %d crc32 %08X' % (k, size, zlib.crc32(record)))
    with open(listing) as f:
        got = [line.rstrip('\n') for line in f]
    if not want:
        return fail('the recording has no frame')
    for k in range(max(len(want), len(got))):
        w = want[k] if k < len(want) else '(none)'
        g = got[k] if k < len(got) else '(none)'
        if w != g:
            return fail('read #%d is [%s], the recording has [%s]' % (k, g, w))
    print('LIVE CHECK: PASS %d frames' % len(want))
    return 0


def fail(why):
    print('LIVE CHECK: FAIL ' + why)
    return 1


if __name__ == '__main__':
    sys.exit(main())
