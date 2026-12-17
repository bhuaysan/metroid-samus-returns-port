#!/usr/bin/env python3
"""Write a synthetic recording that hits one guard of pica-replay's replay.cpp, and print the last
line `pica-replay replay` must end with. Built on make-capture.py's writer and constants only;
every byte is made up here.

  make-capture-guards.py DIR KIND

Frame 1 of each recording is: a plain DisplayTransfer of 64x16 pixels (0x1000 bytes in, 0xC00
out) or a MEMORY record, and then the framebuffer info it causes. Frames 0, 2 and 3 hold only
the framebuffer-info record every frame ends with. A guard that holds ends with the STOP named;
a case that must be accepted ends with "pica: END after 4 frames".

  mem-*          MEMORY records at the ends of VRAM and the linear heap, one byte over or past
                 (STOP), exactly fitting (END), starting one byte below (STOP)
  xfer-*         the transfer's source and output overlap (STOP) or touch (END)
  info-*         framebuffer-info checks: entry index 1 (END) and 2 (STOP), the top screen's
                 right framebuffer other than the left (STOP), the bottom screen in AB (STOP),
                 DMA size 2 (END) and 3 (STOP)
  rows-*         a framebuffer that fits for one row, or for all 400/320 rows, up to the end of
                 the linear heap or of VRAM
  shot-*         a recording for `replay DIR <frame> top.png bottom.png`: shot-last (frame 3,
                 END), shot-end (frame 4 of 4 frames, FAIL), shot-past (frame 9, FAIL)
"""
import importlib.util
import os
import sys

here = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location('make_capture', os.path.join(here, 'make-capture.py'))
mc = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mc)

END = 'pica: END after 4 frames'
TOP, BOTTOM = mc.LINEAR + 0x100000, mc.LINEAR + 0x300000
ROW = 0x2D0
LINEAR_END, VRAM_END = mc.LINEAR + mc.LINEAR_SIZE, mc.VRAM + mc.VRAM_SIZE
SRC = mc.VRAM + 0x10000
OUT = mc.LINEAR + 0x1000


def half(hdr, left, right, fmt, entry=0):
    """One screen's 0x40 bytes: the header word, then entries of seven words (the first unused,
    then left, right, stride, format, two unused), the other entry zero."""
    w = [0] * 16
    w[0] = hdr
    b = 1 + 7 * entry
    w[b + 1], w[b + 2], w[b + 3], w[b + 4] = left, right, ROW, fmt
    return w


def info(top=None, bottom=None):
    t = dict(hdr=0x100, left=TOP, right=TOP, fmt=0x121, entry=0)
    b = dict(hdr=0x100, left=BOTTOM, right=0, fmt=0x101, entry=0)
    t.update(top or {})
    b.update(bottom or {})
    return (mc.FBINFO, mc.words(*(half(**t) + half(**b))))


def transfer(src=SRC, dst=OUT):
    return mc.gx(0x01000103, src, dst, 16 << 16 | 64, 16 << 16 | 64, 0x1000)


def frame1(*records):
    return list(records) + [(mc.FBINFO, mc.words(*[0xFB000000 | i for i in range(32)]))]


def case(kind):
    """(frame 1's records, the last line, the extra arguments of the replay)"""
    ok = [transfer(), info()]
    mem = lambda addr, n: [mc.ranged(mc.MEMORY, addr, mc.counter(n, 5))]

    def outside(addr, n):
        return 'pica: STOP MEMORY 0x%08X+0x%X outside VRAM and the linear heap frame 1' % (addr, n)

    xfer_stop = 'pica: STOP GX DisplayTransfer 0x%08X+0x1000 to 0x%08X+0xC00 frame 1'
    if kind == 'mem-vram-over1':
        return mem(VRAM_END - 4, 5), outside(VRAM_END - 4, 5)
    if kind == 'mem-vram-past1':
        return mem(VRAM_END, 1), outside(VRAM_END, 1)
    if kind == 'mem-vram-below1':
        return mem(mc.VRAM - 1, 1), outside(mc.VRAM - 1, 1)
    if kind == 'mem-vram-exact':
        return mem(VRAM_END - 5, 5), END
    if kind == 'mem-vram-whole':
        return mem(mc.VRAM, mc.VRAM_SIZE), END
    if kind == 'mem-linear-over1':
        return mem(LINEAR_END - 4, 5), outside(LINEAR_END - 4, 5)
    if kind == 'mem-linear-past1':
        return mem(LINEAR_END, 1), outside(LINEAR_END, 1)
    if kind == 'mem-linear-below1':
        return mem(mc.LINEAR - 1, 1), outside(mc.LINEAR - 1, 1)
    if kind == 'mem-linear-exact':
        return mem(LINEAR_END - 5, 5), END
    if kind == 'xfer-overlap-above':    # the output starts inside the input
        return [transfer(SRC, SRC + 0x800), info()], xfer_stop % (SRC, SRC + 0x800)
    if kind == 'xfer-overlap-below':    # the output ends inside the input
        return [transfer(SRC, SRC - 0x400), info()], xfer_stop % (SRC, SRC - 0x400)
    if kind == 'xfer-overlap-same':
        return [transfer(SRC, SRC), info()], xfer_stop % (SRC, SRC)
    if kind == 'xfer-touch-above':      # the output starts where the input ends
        return [transfer(SRC, SRC + 0x1000), info()], END
    if kind == 'xfer-touch-below':      # the output ends where the input starts
        return [transfer(SRC, SRC - 0xC00), info()], END
    if kind == 'info-index1':           # the entry the header names is the second, which is valid
        return [transfer(), info(top=dict(hdr=0x101, entry=1), bottom=dict(hdr=0x101, entry=1))], END
    if kind == 'info-index2-top':
        return [transfer(), info(top=dict(hdr=0x102))], 'pica: STOP FBINFO top header 0x00000102 frame 1'
    if kind == 'info-index2-bottom':
        return [transfer(), info(bottom=dict(hdr=0x102))], 'pica: STOP FBINFO bottom header 0x00000102 frame 1'
    if kind == 'info-ab-right':         # the top screen's AB with a right framebuffer of its own
        return [transfer(), info(top=dict(right=TOP + 0x100))], 'pica: STOP FBINFO top format 0x00000121 frame 1'
    if kind == 'info-ab-bottom':        # AB on the bottom screen, right == left
        return ([transfer(), info(bottom=dict(right=BOTTOM, fmt=0x121))],
                'pica: STOP FBINFO bottom format 0x00000121 frame 1')
    if kind == 'info-dma2':
        return [transfer(), info(top=dict(fmt=0x221), bottom=dict(fmt=0x201))], END
    if kind == 'info-dma3-top':
        return [transfer(), info(top=dict(fmt=0x321))], 'pica: STOP FBINFO top format 0x00000321 frame 1'
    if kind == 'info-dma3-bottom':
        return [transfer(), info(bottom=dict(fmt=0x301))], 'pica: STOP FBINFO bottom format 0x00000301 frame 1'

    def rows(top=None, bottom=None):
        return [transfer(), info(top=top, bottom=bottom)]

    def fb_stop(screen, addr):
        return 'pica: STOP FBINFO %s 0x%08X outside VRAM and the linear heap frame 1' % (screen, addr)

    if kind == 'rows-top-exact':        # 400 rows end at the heap's end
        return rows(top=dict(left=LINEAR_END - 400 * ROW, right=LINEAR_END - 400 * ROW)), END
    if kind == 'rows-top-399':          # 399 rows fit, 400 do not
        a = LINEAR_END - 399 * ROW
        return rows(top=dict(left=a, right=a)), fb_stop('top', a)
    if kind == 'rows-top-1':            # one row fits
        a = LINEAR_END - ROW
        return rows(top=dict(left=a, right=a)), fb_stop('top', a)
    if kind == 'rows-bottom-exact':     # 320 rows end at the end of VRAM
        return rows(bottom=dict(left=VRAM_END - 320 * ROW)), END
    if kind == 'rows-bottom-319':
        a = VRAM_END - 319 * ROW
        return rows(bottom=dict(left=a)), fb_stop('bottom', a)
    if kind == 'rows-bottom-1':
        a = VRAM_END - ROW
        return rows(bottom=dict(left=a)), fb_stop('bottom', a)
    if kind in ('shot-last', 'shot-end', 'shot-past'):
        return ok, {'shot-last': END,
                    'shot-end': 'pica-replay: FAIL frame 4: the recording has 4 frames',
                    'shot-past': 'pica-replay: FAIL frame 9: the recording has 4 frames'}[kind]
    return None


KINDS = ('mem-vram-over1', 'mem-vram-past1', 'mem-vram-below1', 'mem-vram-exact', 'mem-vram-whole',
         'mem-linear-over1', 'mem-linear-past1', 'mem-linear-below1', 'mem-linear-exact',
         'xfer-overlap-above', 'xfer-overlap-below', 'xfer-overlap-same', 'xfer-touch-above',
         'xfer-touch-below', 'info-index1', 'info-index2-top', 'info-index2-bottom', 'info-ab-right',
         'info-ab-bottom', 'info-dma2', 'info-dma3-top', 'info-dma3-bottom', 'rows-top-exact',
         'rows-top-399', 'rows-top-1', 'rows-bottom-exact', 'rows-bottom-319', 'rows-bottom-1',
         'shot-last', 'shot-end', 'shot-past')


def main(argv):
    if len(argv) == 2 and argv[1] == 'list':
        print(' '.join(KINDS))
        return 0
    if len(argv) != 3 or argv[2] not in KINDS:
        print('usage: make-capture-guards.py DIR {%s} | list' % ','.join(KINDS), file=sys.stderr)
        return 2
    records, last = case(argv[2])
    fb = (mc.FBINFO, mc.words(*[0xFB000000 | i for i in range(32)]))
    fr = [[fb], frame1(*records), [fb], [fb]]
    mc.write(argv[1], fr, 'end')
    print(last)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
