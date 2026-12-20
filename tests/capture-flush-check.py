#!/usr/bin/env python3
"""Check the --capture recording of tests/guest/f_capture_flush.c.

  capture-flush-check.py DIR

A flush outside a GX command records only the 32-byte blocks of the linear heap that differ from
what the recording holds, cut to the flushed range. Frame 0's heap records must be exactly the
six below, in order, each with the bytes the program held at its flush; the recording's model
heap must equal the program's heap at both RequestDMAs, and frame 1 must record no heap byte.
Bytes 0x3FE4 and 0x0012 changed in blocks the flushes of step 4 do not wholly cover: 0x3FE4 is
outside 0x3FF0+0x10, so it is recorded only by the RequestDMA's compare. Prints "CAPTURE FLUSH:
PASS ..." (exit 0) or "... FAIL <reason>" (exit 1). The format is tests/capture-check.py's; it
holds no game data.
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
    # (offset, size, the heap whose bytes it holds)
    flushes = [(0x0000, 0x2000, h0), (0x2000, 0x2000, h0), (0x0FE0, 0x40, h1), (0x2040, 0x20, h1),
               (0x0011, 0x3, h2), (0x3FF0, 0x10, h2)]
    want = [(LINEAR + a, bytes(h[a:a + n])) for a, n, h in flushes]
    # The RequestDMA's compare: the one block the flushes left behind, 0x3FE0 (byte 0x3FE4).
    want_dma = [(LINEAR + 0x3FE0, bytes(h2[0x3FE0:0x3FF0]) + bytes(h2[0x3FF0:0x4000]))]
    frames = cc.parse(directory)
    if len(frames) != 3:
        raise cc.Bad('%d frames recorded, want 3' % len(frames))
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
                if dmas == 0 and heap != want + want_dma:
                    got = ', '.join('0x%08x+0x%x' % (a, len(b)) for a, b in heap)
                    exp = ', '.join('0x%08x+0x%x' % (a, len(b)) for a, b in want + want_dma)
                    same = len(heap) == len(want + want_dma) and all(
                        x[0] == y[0] and len(x[1]) == len(y[1]) for x, y in zip(heap, want + want_dma))
                    raise cc.Bad('frame 0: heap records %s, want %s%s' %
                                 (got, exp, ' (same ranges, other bytes)' if same else ''))
                if bytes(model) != bytes(h2):
                    bad = [i for i in range(HEAP_SIZE) if model[i] != h2[i]]
                    raise cc.Bad('frame %d record %d: the model heap differs from the guest heap at %s '
                                 '(%d bytes)' % (frame, k, ', '.join('0x%04x' % i for i in bad[:6]), len(bad)))
                dmas += 1
        if frame == 1 and heap:
            raise cc.Bad('frame 1 recorded %d heap records, want none (nothing changed)' % len(heap))
    if dmas != 2:
        raise cc.Bad('%d RequestDMAs recorded, want 2' % dmas)
    return 'CAPTURE FLUSH: PASS %d frames, 7 heap records, the model equals the guest heap at 2 commands' % len(frames)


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
