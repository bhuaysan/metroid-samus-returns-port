#!/usr/bin/env python3
"""Write a synthetic recording whose frame 1 carries one MEMORY record that crosses, or lies
past, the end of VRAM or the linear heap (a weakened bound in place()), and print what
`pica-replay replay` must print. Built on make-capture.py's frames and expectations.

  make-capture-edge.py DIR KIND

  vram-over     0x1F5FFFFC+8: starts inside VRAM, ends 4 bytes past it
  vram-past     0x1F600000+4: starts at VRAM's end
  vram-below    0x1EFFFFF8+16: starts before VRAM, ends inside it
  linear-over   0x37FFFFFC+8: starts inside the heap, ends 4 bytes past it
  linear-past   0x38000000+4: starts at the heap's end
  linear-below  0x2FFFFFF8+16: starts before the heap, ends inside it

Each ends with "pica: STOP MEMORY 0x<addr>+0x<size> outside VRAM and the linear heap frame 1".
"""
import importlib.util
import os
import sys

here = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location('make_capture', os.path.join(here, 'make-capture.py'))
mc = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mc)

KINDS = {
    'vram-over': (mc.VRAM + mc.VRAM_SIZE - 4, 8),
    'vram-past': (mc.VRAM + mc.VRAM_SIZE, 4),
    'vram-below': (mc.VRAM - 8, 16),
    'linear-over': (mc.LINEAR + mc.LINEAR_SIZE - 4, 8),
    'linear-past': (mc.LINEAR + mc.LINEAR_SIZE, 4),
    'linear-below': (mc.LINEAR - 8, 16),
}

if len(sys.argv) != 3 or sys.argv[2] not in KINDS:
    print('usage: make-capture-edge.py DIR {%s}' % ','.join(KINDS), file=sys.stderr)
    sys.exit(2)
addr, size = KINDS[sys.argv[2]]
fr = mc.frames('end')
fr[1] = [mc.ranged(mc.MEMORY, addr, mc.counter(size, 5)), fr[1][-1]]
mc.write(sys.argv[1], fr, 'end')
sys.stdout.write(mc.expected(fr, 'end', sys.argv[1]))
