#!/usr/bin/env python3
"""Check the --capture recording of tests/guest/f_capture_heap_edge.c.

  capture-heap-edge-check.py DIR

Replays the recording's MEMORY records onto a model of the linear heap (4 pages) and compares the
model, at each of the program's three RequestDMAs, with the heap the program held then: frame 0
every byte, frame 1 the same with five bytes (0x0000, 0x1FFF, 0x2040, 0x209F, 0x3FFF) changed,
frame 2 unchanged. Frame 1 must record exactly the five 32-byte blocks that hold them, frame 2
no heap byte. Prints "CAPTURE HEAP EDGE: PASS ..." (exit 0) or "... FAIL <reason>" (exit 1).
The format is tests/capture-check.py's; it holds no game data.
"""
import importlib.util
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location('capture_check', os.path.join(HERE, 'capture-check.py'))
cc = importlib.util.module_from_spec(spec)
spec.loader.exec_module(cc)

LINEAR, HEAP_SIZE = 0x30000000, 0x4000
CHANGED = (0x0000, 0x1FFF, 0x2040, 0x209F, 0x3FFF)


def check(directory):
    h0 = bytearray((i * 7 + 1) & 0xFF for i in range(HEAP_SIZE))
    h1 = bytearray(h0)
    for at in CHANGED:
        h1[at] ^= 0xFF
    want = [bytes(h0), bytes(h1), bytes(h1)]
    frames = cc.parse(directory)
    model = bytearray(HEAP_SIZE)
    seen = 0
    for frame, records in frames:
        heap_bytes = 0
        for k, r in enumerate(records):
            if r[0] == cc.MEMORY and LINEAR <= r[1] < LINEAR + HEAP_SIZE:
                a = r[1] - LINEAR
                if a + len(r[2]) > HEAP_SIZE:
                    raise cc.Bad('frame %d record %d: heap record past the heap' % (frame, k))
                model[a:a + len(r[2])] = r[2]
                heap_bytes += len(r[2])
            elif r[0] == cc.GX and r[1][0] == 0x01000100:
                if seen == 3:
                    raise cc.Bad('a fourth RequestDMA in frame %d' % frame)
                if bytes(model) != want[seen]:
                    bad = [i for i in range(HEAP_SIZE) if model[i] != want[seen][i]]
                    raise cc.Bad('frame %d record %d: the model heap differs from the guest heap at %s '
                                 '(%d bytes)' % (frame, k, ', '.join('0x%04x' % i for i in bad[:6]), len(bad)))
                seen += 1
        if frame == 1 and heap_bytes != len(CHANGED) * 32:
            raise cc.Bad('frame 1 recorded %d heap bytes, want %d (%d 32-byte blocks)' %
                         (heap_bytes, len(CHANGED) * 32, len(CHANGED)))
        if frame == 2 and heap_bytes != 0:
            raise cc.Bad('frame 2 recorded %d heap bytes, want 0 (nothing changed)' % heap_bytes)
    if seen != 3:
        raise cc.Bad('%d RequestDMAs recorded, want 3' % seen)
    return 'CAPTURE HEAP EDGE: PASS %d frames, the model equals the guest heap at 3 commands' % len(frames)


def main(argv):
    if len(argv) != 2:
        print('usage: capture-heap-edge-check.py DIR', file=sys.stderr)
        return 2
    try:
        print(check(argv[1]))
    except (cc.Bad, OSError) as e:
        print('CAPTURE HEAP EDGE: FAIL %s' % e)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
