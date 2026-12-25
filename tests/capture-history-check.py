#!/usr/bin/env python3
"""The recording of tests/guest/f_fault_history.c: every write reaches it, whichever pages the write
tracking opens ahead of a fault.

  capture-history-check.py DIR    replays the MEMORY records onto a model of the linear heap and
                                  compares the model, at each of the program's 15 RequestDMAs, with
                                  the heap the program held then

  capture-history-check.py DIR predict   the same for tests/guest/f_fault_predict.c's recording
                                  and its 20 commands
  capture-history-check.py DIR caps      the same for tests/guest/f_predict_caps.c's, 600 pages
                                  and 281 commands
  capture-history-check.py DIR limit   the same for tests/guest/f_bridge_limit.c's, 60 pages and
                                  4 commands

Prints "CAPTURE HISTORY: PASS ..." (exit 0) or "CAPTURE HISTORY: FAIL <reason>" (exit 1).
"""
import importlib.util
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location('capture_check', os.path.join(HERE, 'capture-check.py'))
cc = importlib.util.module_from_spec(spec)
spec.loader.exec_module(cc)

LINEAR, HEAP_SIZE, COMMANDS = 0x30000000, 0x10000, 15


def expected_heaps():
    """The heap f_fault_history.c holds at its RequestDMAs."""
    heap = bytearray(HEAP_SIZE)
    for n in range(16):
        heap[n * 0x1000] = n + 1
    out = [bytes(heap)]
    writes = {10: (0, 5), 11: (0,), 12: (0, 5), 13: (), 14: (8,)}
    for f in range(1, COMMANDS):
        for n in writes.get(f, (0,)):
            heap[n * 0x1000 + 1] = f
        out.append(bytes(heap))
    return out


def predict_heaps():
    """The heap f_fault_predict.c holds at its RequestDMAs; P14 is freed in frame 15, and nothing
    records it after."""
    heap = bytearray(HEAP_SIZE)
    for n in range(15):
        heap[n * 0x1000] = n + 1
    out = [bytes(heap)]
    for f in range(1, 20):
        pages = [2] if f <= 12 or f == 19 else []
        if f % 2 == 0:
            pages += [0] + ([12, 14] if f <= 14 else [])
        for n in pages:
            heap[n * 0x1000 + 1] = f
        out.append(bytes(heap))
    return out


def caps_heaps():
    """The heap f_predict_caps.c holds at its RequestDMAs."""
    heap = bytearray(600 * 0x1000)
    for n in range(600):
        heap[n * 0x1000] = (n + 1) & 0xFF
    out = [bytes(heap)]
    for f in range(1, 5):
        for n in range(600):
            heap[n * 0x1000 + 1] = f
        out.append(bytes(heap))
        for k in range(1, 70):
            heap[k * 0x1000 + 2] = f
            out.append(bytes(heap))
    return out


def limit_heaps():
    """The heap f_bridge_limit.c holds at its RequestDMAs."""
    heap = bytearray(HEAP_SIZE * 4)
    for n in list(range(34)) + [41, 50]:
        heap[n * 0x1000] = n + 1
    out = [bytes(heap)]
    for n in (0, 32, 33, 41, 50):
        heap[n * 0x1000 + 1] = n if n else 1
    return out + [bytes(heap)] * 3


def check(directory, want=None, quiet_frame=13):
    frames = cc.parse(directory)
    want = want or expected_heaps()
    commands, size = len(want), len(want[0])
    model = bytearray(size)
    seen = 0
    for frame, records in frames:
        for k, r in enumerate(records):
            if r[0] == cc.MEMORY and LINEAR <= r[1] < LINEAR + size:
                a = r[1] - LINEAR
                model[a:a + len(r[2])] = r[2]
                if frame == quiet_frame:
                    raise cc.Bad('frame 13 record %d: a heap record, though nothing changed' % k)
            elif r[0] == cc.GX and r[1][0] == 0x01000100:
                if seen == commands or bytes(model) != want[seen]:
                    raise cc.Bad('frame %d record %d: the model heap differs from the guest heap' % (frame, k))
                seen += 1
    if seen != commands:
        raise cc.Bad('%d RequestDMAs recorded, want %d' % (seen, commands))
    return 'CAPTURE HISTORY: PASS the model equals the guest heap at %d commands' % commands


def main(argv):
    heaps = {'predict': predict_heaps, 'caps': caps_heaps, 'limit': limit_heaps}
    if len(argv) != 2 and (len(argv) != 3 or argv[2] not in heaps):
        print('usage: capture-history-check.py DIR [predict|caps|limit]', file=sys.stderr)
        return 2
    try:
        print(check(argv[1]) if len(argv) == 2 else check(argv[1], heaps[argv[2]](), None))
    except (cc.Bad, OSError) as e:
        print('CAPTURE HISTORY: FAIL %s' % e)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
