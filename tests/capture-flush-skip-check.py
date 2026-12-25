#!/usr/bin/env python3
"""Check the --capture recording of tests/guest/f_capture_flush_skip.c.

  capture-flush-skip-check.py DIR LOG

The program's writes, flushes and commands are replayed on a model of its linear heap, and every
record a compare of the whole flushed range (or, at a RequestDMA, of the whole heap) would make
is computed: the 32-byte blocks that differ from what the recording holds, one record per run,
cut to the range. The recording's heap records must be exactly those, in order. LOG is the run
with --measure 1: its flushes must have compared only the pages not guarded. Prints "CAPTURE
FLUSH SKIP: PASS ..." (exit 0) or "... FAIL <reason>" (exit 1). The format is
tests/capture-check.py's; it holds no game data.
"""
import importlib.util
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location('capture_check', os.path.join(HERE, 'capture-check.py'))
cc = importlib.util.module_from_spec(spec)
spec.loader.exec_module(cc)

LINEAR = 0x30000000
B, F, C = 0x2000, 0x22000, 0x23000   # offsets in the linear heap
B_SIZE = 0x20000
END = C + 0x2000


def expected():
    """The heap records of each frame up to its RequestDMA."""
    guest, held = bytearray(END), bytearray(END)
    frames, out = [], []

    def compare(at, size):
        run, first = None, len(out)
        end = at + size
        while at < end:
            to = min(at // 32 * 32 + 32, end)
            if guest[at:to] != held[at:to]:
                run = at if run is None else run
            elif run is not None:
                out.append((LINEAR + run, bytes(guest[run:at])))
                run = None
            at = to
        if run is not None:
            out.append((LINEAR + run, bytes(guest[run:end])))
        for a, data in out[first:]:
            held[a - LINEAR:a - LINEAR + len(data)] = data

    def dma(*ranges):
        for at, size in ranges:
            compare(at, size)
        frames.append(list(out))
        out.clear()

    def flip(at):
        guest[at] ^= 0xFF

    for i in range(B_SIZE):
        guest[B + i] = (i * 7 + 1) & 0xFF
    guest[F + 5] = 0x55
    compare(B, B_SIZE)
    dma((0, C))                 # the heap ends at F's end
    compare(B + 0x13, B_SIZE - 0x13 - 0x1F)
    flip(B + 0x2000)
    flip(B + 0x16005)
    compare(B + 0x13, B_SIZE - 0x13 - 0x1F)
    flip(B + 0x2001)
    compare(B + 0x0FF0, 0x20)
    compare(B + 0x1FF0, 0x41)
    flip(B + 0xAFFF)
    compare(B + 0xAFF0, 0x25)
    guest[C + 0x20] = 1
    guest[C + 0x1FE1] = 2
    compare(C + 0x11, 0x2000 - 0x22)
    flip(B + 0x18007)
    dma((0, F), (C, 0x2000))    # F is freed
    compare(B, B_SIZE)
    flip(B + 0x21)
    guest[C + 0x40] = 3
    compare(B + 1, B_SIZE - 2)
    compare(C, 0x2000)
    dma((0, F), (C, 0x2000))
    return frames


def check(directory, log):
    want = expected()
    frames = cc.parse(directory)
    if len(frames) != 4:
        raise cc.Bad('%d frames recorded, want 4' % len(frames))
    total = 0
    for frame, records in frames:
        heap = [(r[1], r[2]) for r in records if r[0] == cc.MEMORY and LINEAR <= r[1] < LINEAR + END]
        w = want[frame] if frame < len(want) else []
        if heap != w:
            def names(v):
                return ', '.join('0x%08x+0x%x' % (a, len(d)) for a, d in v)
            raise cc.Bad('frame %d: heap records %s, want %s' % (frame, names(heap), names(w)))
        total += len(heap)
    with open(log, errors='replace') as f:
        pages = re.findall(r'^guest: MEASURE frames (\d+)-.* ([0-9]+) flush pages compared', f.read(), re.M)
    if pages != [('1', '22'), ('2', '11')]:
        raise cc.Bad('flush pages compared per frame %s, want frame 1: 22, frame 2: 11' % pages)
    return 'CAPTURE FLUSH SKIP: PASS %d heap records as a full compare makes them' % total


def main(argv):
    if len(argv) != 3:
        print('usage: capture-flush-skip-check.py DIR LOG', file=sys.stderr)
        return 2
    try:
        print(check(argv[1], argv[2]))
    except (cc.Bad, OSError) as e:
        print('CAPTURE FLUSH SKIP: FAIL %s' % e)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
