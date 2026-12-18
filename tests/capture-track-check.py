#!/usr/bin/env python3
"""The recording of tests/guest/f_capture_track.c: every writer of the linear heap reaches it under
the write tracking.

  capture-track-check.py DIR    replays the MEMORY records onto a model of the linear heap and
                                compares the model, at each of the program's four RequestDMAs,
                                with the heap the program held then

Prints "CAPTURE TRACK: PASS ..." (exit 0) or "CAPTURE TRACK: FAIL <reason>" (exit 1). The format
is tests/capture-check.py's; it holds no game data (the RomFS bytes are tests/guest/build.sh's
synthetic image, byte p = (p ^ (p >> 8)) & 0xFF, read at --romfs offset 0x1000).
"""
import importlib.util
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location('capture_check', os.path.join(HERE, 'capture-check.py'))
cc = importlib.util.module_from_spec(spec)
spec.loader.exec_module(cc)

LINEAR, HEAP_SIZE = 0x30000000, 0x5000
ROMFS_AT = 0x1000   # tests/guest/run.sh: --romfs romfs.bin:0x1000:0x1800


def expected_heaps():
    """The heap f_capture_track.c holds at its four RequestDMAs (page 4 is zero until frame 1)."""
    h0 = bytearray(HEAP_SIZE)
    h0[0:0x4000] = bytes((i * 7 + 1) & 0xFF for i in range(0x4000))
    h1 = bytearray(h0)
    h1[0x0123] = 0x5A
    h1[0x0FE0:0x1020] = bytes((p ^ (p >> 8)) & 0xFF for p in range(ROMFS_AT + 0x200, ROMFS_AT + 0x240))
    h1[0x2201] = 1
    h1[0x4010] = 0x33
    h2 = bytearray(h1)
    h2[0x0124] = 0x6B
    h2[0x4FFF] = 0x44
    h2[0x0FFF] = 0x77
    h2[0x4000] = 0x88
    return [bytes(h0), bytes(h1), bytes(h2), bytes(h2)]


def check(directory):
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
                # A record is a run of 32-byte blocks that differ from the heap the recording
                # holds (capture.cpp record_changes): each block of it differs from the model,
                # so a run that crosses pages not compared shows as unchanged blocks inside a
                # record.
                if a % 32 != 0 or len(r[2]) % 32 != 0:
                    raise cc.Bad('frame %d record %d: heap record at 0x%04x length %d is not whole blocks' % (frame, k, a, len(r[2])))
                for b in range(0, len(r[2]), 32):
                    if bytes(model[a + b:a + b + 32]) == r[2][b:b + 32]:
                        raise cc.Bad('frame %d record %d: the block at 0x%04x equals the model: a record '
                                     'reaches across blocks that did not change' % (frame, k, a + b))
                model[a:a + len(r[2])] = r[2]
                heap_bytes += len(r[2])
            elif r[0] == cc.GX and r[1][0] == 0x01000100:
                if seen == 4:
                    raise cc.Bad('a fifth RequestDMA in frame %d' % frame)
                if bytes(model) != want[seen]:
                    bad = [i for i in range(HEAP_SIZE) if model[i] != want[seen][i]]
                    raise cc.Bad('frame %d record %d: the model heap differs from the guest heap '
                                 'at 0x%04x (model %02x, guest %02x), %d bytes differ' %
                                 (frame, k, bad[0], model[bad[0]], want[seen][bad[0]], len(bad)))
                seen += 1
        if frame == 3 and heap_bytes != 0:
            raise cc.Bad('frame 3 recorded %d heap bytes, want 0 (nothing changed)' % heap_bytes)
    if seen != 4:
        raise cc.Bad('%d RequestDMAs recorded, want 4' % seen)
    return 'CAPTURE TRACK: PASS %d frames, the model equals the guest heap at 4 commands' % len(frames)


def main(argv):
    if len(argv) != 2:
        print('usage: capture-track-check.py DIR', file=sys.stderr)
        return 2
    try:
        print(check(argv[1]))
    except (cc.Bad, OSError) as e:
        print('CAPTURE TRACK: FAIL %s' % e)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
