#!/usr/bin/env python3
"""Check the --capture recording of tests/guest/f_capture_flush.c.

  capture-flush-check.py DIR

A flush inside the linear heap records nothing by itself. Frame 0's heap records must be exactly
one, before the first RequestDMA, with the heap the program holds there; the recording's model
heap must equal the program's heap at both RequestDMAs, and frame 1 must record no heap byte.
Frame 2 has a flush and no command: its two changed blocks, the flushed and the other, must be
the last records before the FBINFO. Frames 3 and 4 have no flush and must record no heap byte.
Prints "CAPTURE FLUSH: PASS ..." (exit 0) or "... FAIL <reason>" (exit 1). The format is
tests/capture-check.py's; it holds no game data.
"""
import importlib.util
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location('capture_check', os.path.join(HERE, 'capture-check.py'))
cc = importlib.util.module_from_spec(spec)
spec.loader.exec_module(cc)

LINEAR, HEAP_SIZE = 0x30000000, 0x4000


def check(directory):
    h0 = bytearray((i * 7 + 1) & 0xFF for i in range(HEAP_SIZE))
    h1 = bytearray(h0)
    for at in (0x0FFF, 0x1000, 0x2050):
        h1[at] ^= 0xFF
    h2 = bytearray(h1)
    for at in (0x0012, 0x3FE4, 0x3FFF):
        h2[at] ^= 0xFF
    h3 = bytearray(h2)
    for at in (0x1005, 0x3000):
        h3[at] ^= 0xFF
    want_dma = [(LINEAR, bytes(h2))]
    want_end = [(LINEAR + a, bytes(h3[a:a + 32])) for a in (0x1000, 0x3000)]
    frames = cc.parse(directory)
    if len(frames) != 5:
        raise cc.Bad('%d frames recorded, want 5' % len(frames))
    model = bytearray(HEAP_SIZE)
    dmas = 0
    for frame, records in frames:
        heap = []
        for k, r in enumerate(records):
            if r[0] == cc.MEMORY and LINEAR <= r[1] < LINEAR + HEAP_SIZE:
                a = r[1] - LINEAR
                if a + len(r[2]) > HEAP_SIZE:
                    raise cc.Bad('frame %d record %d: heap record past the heap' % (frame, k))
                model[a:a + len(r[2])] = r[2]
                heap.append((r[1], r[2]))
            elif r[0] == cc.GX and r[1][0] == 0x01000100:
                if dmas == 0 and heap != want_dma:
                    got = ', '.join('0x%08x+0x%x' % (a, len(b)) for a, b in heap)
                    exp = ', '.join('0x%08x+0x%x' % (a, len(b)) for a, b in want_dma)
                    same = len(heap) == len(want_dma) and all(
                        x[0] == y[0] and len(x[1]) == len(y[1]) for x, y in zip(heap, want_dma))
                    raise cc.Bad('frame 0: heap records %s, want %s%s' %
                                 (got, exp, ' (same ranges, other bytes)' if same else ''))
                if bytes(model) != bytes(h2):
                    bad = [i for i in range(HEAP_SIZE) if model[i] != h2[i]]
                    raise cc.Bad('frame %d record %d: the model heap differs from the guest heap at %s '
                                 '(%d bytes)' % (frame, k, ', '.join('0x%04x' % i for i in bad[:6]), len(bad)))
                dmas += 1
        if frame in (1, 3, 4) and heap:
            raise cc.Bad('frame %d recorded %d heap records, want none' % (frame, len(heap)))
        if frame == 2:
            last = [(r[1], r[2]) for r in records[-3:-1] if r[0] == cc.MEMORY]
            if heap != want_end or last != want_end or records[-1][0] != cc.FBINFO:
                raise cc.Bad('frame 2: heap records %s, want %s, last before the FBINFO' %
                             ([hex(a) for a, _ in heap], [hex(a) for a, _ in want_end]))
    if dmas != 2:
        raise cc.Bad('%d RequestDMAs recorded, want 2' % dmas)
    return 'CAPTURE FLUSH: PASS %d frames, 3 heap records, the model equals the guest heap at 2 commands' % len(frames)


def main(argv):
    if len(argv) != 2:
        print('usage: capture-flush-check.py DIR', file=sys.stderr)
        return 2
    try:
        print(check(argv[1]))
    except (cc.Bad, OSError) as e:
        print('CAPTURE FLUSH: FAIL %s' % e)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
