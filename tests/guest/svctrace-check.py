#!/usr/bin/env python3
"""Run tools/azahar-svctrace.py against a stand-in for gdb's Python module and check its trace.

  svctrace-check.py <scratch dir>

The stand-in holds registers, memory, threads and breakpoints; its "continue" plays a list of
events (a thread reaching an address with given registers) and calls stop() of the breakpoint
at that address, as gdb does; an address without a breakpoint is passed unseen, so a missing
return breakpoint loses its ret line. Every value is made up here (AGENTS.md section 1).

  leaf   0x002fd750 is "svc 0x32; bx lr" (docs/titles/msr.md section 14): a request with the
         command buffer in r1, one with it only at [sp, #4], two threads in the leaf at once
         returning to two Thumb callers in the other order, and an ARM site + 8 request
  bad    a leaf request whose [sp, #4] is not TLS + 0x80: a named STOP, nothing after it

Prints "SVCTRACE CHECK: PASS 2 cases" (exit 0) or "SVCTRACE CHECK: FAIL <case>: <why>" (exit 1).
"""
import os
import runpy
import sys
import types

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPT = os.path.join(HERE, '..', '..', 'tools', 'azahar-svctrace.py')
LEAF, ARM_SITE, OTHER = 0x002fd750, 0x00137b4c, 0x00113fe0
TLS1, TLS2 = 0x1ff82000, 0x1ff82200   # two threads' blocks; TLS + 0x80 is the command buffer


class Stand:
    def __init__(self, events):
        self.events, self.mem, self.regs, self.th = list(events), {}, {}, 1
        self.bps, self.specs = {}, []
        self.mem[LEAF + 4] = 0xe12fff1e      # bx lr
        self.mem[ARM_SITE + 4] = 0xe1a00000  # a mov: neither branches nor writes r0
        self.mem[OTHER + 4] = 0xe1a00000

    def module(self):
        g = types.ModuleType('gdb')
        stand = self

        class Breakpoint:
            def __init__(self, spec, internal=False):
                stand.specs.append(spec)
                stand.bps[int(spec[3:], 16) & ~1] = self
        g.Breakpoint = Breakpoint
        g.error = RuntimeError
        g.parse_and_eval = lambda e: stand.regs.get(e[1:], 0)
        g.selected_thread = lambda: types.SimpleNamespace(num=stand.th)
        g.selected_inferior = lambda: types.SimpleNamespace(
            read_memory=lambda a, n: stand.mem.get(a, 0).to_bytes(4, 'little'))
        g.write = lambda s: None
        g.execute = self.execute
        return g

    def execute(self, command):
        if command != 'continue':
            return
        while self.events:
            th, pc, regs, mem = self.events.pop(0)
            self.th, self.regs = th, dict(regs, pc=pc)
            self.mem.update(mem)
            bp = self.bps.get(pc)
            if bp is not None and bp.stop():
                return


def cmd(tls, *w):
    return {tls + 0x80 + 4 * i: v for i, v in enumerate(w)}


def run(directory, name, events, sites):
    stand = Stand(events)
    sys.modules['gdb'] = stand.module()
    out = os.path.join(directory, name + '.txt')
    with open(os.path.join(directory, name + '-sites.txt'), 'w') as f:
        f.write(''.join('%08x %x\n' % s for s in sites))
    os.environ.update(TRACE_SITES=f.name, TRACE_OUT=out, TRACE_LIMIT='100')
    runpy.run_path(SCRIPT, run_name='__main__')
    lines = [l for l in open(out).read().splitlines() if not l.startswith('# ') or 'STOP' in l]
    return lines, stand.specs


def svc(imm, th, r, lr, site, words=None):
    line = 'svc 0x%02x th=%d %s lr=%08x site=%08x' % (
        imm, th, ' '.join('r%d=%08x' % (i, r.get('r%d' % i, 0)) for i in range(5)), lr, site)
    return line + (' cmd=' + ','.join('%08x' % w for w in words) if words else '')


def leaf_case(directory):
    sp1, sp2 = 0x0ffffe00, 0x0fffd000
    r_a = {'r1': TLS1 + 0x80, 'lr': 0x00100449, 'sp': sp1}            # buffer in r1
    r_b = {'r0': 0x11, 'lr': 0x002febe5, 'sp': sp2}                    # buffer at [sp, #4] only
    r_c = {'r4': TLS1 + 0x80, 'lr': 0x00ffffff, 'sp': sp1}             # the ARM site
    r_d = {'r0': 0x22, 'lr': 0x00100449, 'sp': sp1}
    events = [
        (1, OTHER, {'r0': 5}, {}),
        (1, LEAF, r_a, cmd(TLS1, 0x00050100, 1, 2, 3)),
        (1, 0x00100448, {'r0': 0}, cmd(TLS1, 0x00050042, 0, 0, 0x55)),
        (2, LEAF, r_b, {**cmd(TLS2, 0x000c0000, 4, 5, 6), sp2 + 4: TLS2 + 0x80}),
        (1, LEAF, r_d, {**cmd(TLS1, 0x00010082, 7, 8, 9), sp1 + 4: TLS1 + 0x80}),
        (1, 0x00100448, {'r0': 0}, cmd(TLS1, 0x00010040, 0, 0, 0)),
        (2, 0x002febe4, {'r0': 0xc8a0cffc}, cmd(TLS2, 0x000c0040, 1, 0, 0)),
        (1, ARM_SITE, r_c, cmd(TLS1, 0x002d0000, 0, 0, 0)),
        (1, ARM_SITE + 8, {'r0': 0}, cmd(TLS1, 0x002d0040, 0, 0, 0)),
    ]
    got, specs = run(directory, 'leaf', events, [(OTHER, 0x21), (LEAF, 0x32), (ARM_SITE, 0x32)])
    want = [
        svc(0x21, 1, {'r0': 5}, 0, OTHER),
        svc(0x32, 1, r_a, 0x00100449, LEAF, (0x00050100, 1, 2, 3)),
        'ret th=1 site=%08x r0=00000000 reply=00050042,00000000,00000000,00000055' % LEAF,
        svc(0x32, 2, r_b, 0x002febe5, LEAF, (0x000c0000, 4, 5, 6)),
        svc(0x32, 1, r_d, 0x00100449, LEAF, (0x00010082, 7, 8, 9)),
        'ret th=1 site=%08x r0=00000000 reply=00010040,00000000,00000000,00000000' % LEAF,
        'ret th=2 site=%08x r0=c8a0cffc reply=000c0040,00000001,00000000,00000000' % LEAF,
        svc(0x32, 1, r_c, 0x00ffffff, ARM_SITE, (0x002d0000, 0, 0, 0)),
        'ret th=1 site=%08x r0=00000000 reply=002d0040,00000000,00000000,00000000' % ARM_SITE,
    ]
    if got != want:
        return 'trace\n  got  %s\n  want %s' % ('\n       '.join(got), '\n       '.join(want))
    # The Thumb callers' return breakpoints keep bit 0, so gdb places Thumb breakpoints.
    if '*0x100449' not in specs or '*0x2febe5' not in specs or '*0x137b54' not in specs:
        return 'breakpoints %s' % specs
    return None


def bad_case(directory):
    r = {'r0': 1, 'lr': 0x00100449, 'sp': 0x0ffffe00}
    events = [(1, LEAF, r, {0x0ffffe04: 0x0fff0000}), (1, OTHER, {}, {})]
    got, _ = run(directory, 'bad', events, [(LEAF, 0x32), (OTHER, 0x21)])
    want = ['# azahar-svctrace: STOP neither a register nor [sp, #4] (0x0fff0000) holds TLS + 0x80 '
            'at the leaf site 0x002fd750']
    return None if got == want else 'trace %s, want %s' % (got, want)


def main(argv):
    if len(argv) != 2:
        print('usage: svctrace-check.py <scratch dir>', file=sys.stderr)
        return 2
    for name, case in (('leaf', leaf_case), ('bad', bad_case)):
        why = case(argv[1])
        if why is not None:
            print('SVCTRACE CHECK: FAIL %s: %s' % (name, why))
            return 1
    print('SVCTRACE CHECK: PASS 2 cases')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
