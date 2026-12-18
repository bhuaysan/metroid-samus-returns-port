#!/usr/bin/env python3
"""Two checks of a --capture recording that tests/capture-check.py does not make.

  capture-heap-check.py heap DIR     replays the MEMORY records onto a model of the linear heap and
                                     compares the model, at each of the three RequestDMAs of
                                     tests/guest/f_capture_heap.c, with the heap that program held
  capture-heap-check.py killed DIR   the recording of tests/guest/c_capture_kill.c, a run that was
                                     killed (no exit handler): it holds frames 0-2, whole and
                                     indexed, because both files are flushed at every frame's end

Prints "CAPTURE HEAP: PASS ..." / "CAPTURE KILLED: PASS ..." (exit 0) or "... FAIL <reason>"
(exit 1). The format is tests/capture-check.py's; it holds no game data.
"""
import importlib.util
import os
import shutil
import struct
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location('capture_check', os.path.join(HERE, 'capture-check.py'))
cc = importlib.util.module_from_spec(spec)
spec.loader.exec_module(cc)

LINEAR, HEAP_SIZE = 0x30000000, 0x4000


def expected_heaps():
    """The heap f_capture_heap.c holds at its three RequestDMAs."""
    h0 = bytearray((i * 7 + 1) & 0xFF for i in range(HEAP_SIZE))
    h1 = bytearray(h0)
    h1[0x114], h1[0x1000 + 0x8F5], h1[0x3000 + 0x004] = 0x5A, 0xA5, 0x77
    return [bytes(h0), bytes(h1), bytes(h1)]


def heap(directory):
    frames = cc.parse(directory)
    want = expected_heaps()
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
                    bad = next(i for i in range(HEAP_SIZE) if model[i] != want[seen][i])
                    raise cc.Bad('frame %d record %d: the model heap differs from the guest heap '
                                 'at 0x%04x (model %02x, guest %02x), %d bytes differ' %
                                 (frame, k, bad, model[bad], want[seen][bad],
                                  sum(1 for i in range(HEAP_SIZE) if model[i] != want[seen][i])))
                seen += 1
        # Frame 1 records exactly the three changed 32-byte blocks, frame 2 nothing.
        if frame == 1 and heap_bytes != 3 * 32:
            raise cc.Bad('frame 1 recorded %d heap bytes, want %d (three 32-byte blocks)' % (heap_bytes, 3 * 32))
        if frame == 2 and heap_bytes != 0:
            raise cc.Bad('frame 2 recorded %d heap bytes, want 0 (nothing changed)' % heap_bytes)
    if seen != 3:
        raise cc.Bad('%d RequestDMAs recorded, want 3' % seen)
    return 'CAPTURE HEAP: PASS %d frames, the model equals the guest heap at 3 commands' % len(frames)


def killed(directory):
    """Cut capture.bin after the last indexed frame (a kill may fall between the two flushes),
    then read it as any recording."""
    data = open(os.path.join(directory, 'capture.bin'), 'rb').read()
    index = open(os.path.join(directory, 'index.bin'), 'rb').read()
    n = max(0, (len(index) - 16) // 16)
    if n < 3:
        raise cc.Bad('index.bin holds %d frames after the kill, want at least 3' % n)
    frame, size, low, high = struct.unpack_from('<4I', index, 16 + 16 * (n - 1))
    end = (high << 32 | low) + size
    if end > len(data):
        raise cc.Bad('index.bin names frame %d, which is not all in capture.bin' % (n - 1))
    tmp = tempfile.mkdtemp()
    try:
        open(os.path.join(tmp, 'capture.bin'), 'wb').write(data[:end])
        open(os.path.join(tmp, 'index.bin'), 'wb').write(index[:16 + 16 * n])
        frames = cc.parse(tmp)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    kinds = [r[0] for r in frames[0][1]]
    if cc.GX not in kinds or cc.MEMORY not in kinds:
        raise cc.Bad('frame 0 holds no GX and MEMORY record')
    return 'CAPTURE KILLED: PASS %d whole frames after the kill' % len(frames)


def main(argv):
    if len(argv) != 3 or argv[1] not in ('heap', 'killed'):
        print('usage: capture-heap-check.py heap|killed DIR', file=sys.stderr)
        return 2
    try:
        print((heap if argv[1] == 'heap' else killed)(argv[2]))
    except (cc.Bad, OSError) as e:
        print('CAPTURE %s: FAIL %s' % (argv[1].upper(), e))
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
