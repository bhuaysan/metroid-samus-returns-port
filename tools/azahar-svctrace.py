# Trace the game's svc calls through Azahar's GDB stub.
# Start the installed, unmodified Azahar with its stub:
#   flatpak run --user --socket=x11 --env=QT_QPA_PLATFORM=xcb org.azahar_emu.Azahar -g 24689 <rom.cci>
# then: TRACE_SITES=<file of "addr imm" lines> TRACE_OUT=build/oracle/<name>.txt TRACE_LIMIT=<n> \
#   gdb -batch -nx -x tools/azahar-svctrace.py
# The sites are the game's own svc instructions: `python3 tools/trace-diff.py sites <our trace>`
# lists those our guest's --svc-trace reached. The lines are those of the guest's --svc-trace
# (runtime/hle/svc.cpp): svc, gdb thread, r0-r4, lr, site, and at SendSyncRequest the first four
# words of the request and, on a ret line, r0 and the reply's four words.
# Where the SendSyncRequest wrappers keep TLS + 0x80 is recorded in docs/titles/msr.md section 14, read
# from build/import/code.elf: 49 of the 51 wrappers leave the command-buffer address in r4, one
# leaves it in r5 (there r4 is TLS + 0x180), and one is a bare `svc #0x32; bx lr` thunk with no
# register setup whose 79 callers leave the address in [sp, #4]. The script reads whichever
# register holds TLS + 0x80; at the bare thunk it reads [sp, #4]. A site where neither locates
# TLS + 0x80 stops by name instead of reading a guessed address.
# The reply is read two instructions after the svc, not one: a request Azahar answers later
# reports site + 4 while gdb steps over the entry breakpoint, before the reply is written.
# At 50 of the 51 sites the instruction after the svc is `and`/`ands r1, r0, ...` or
# `stm r5, {r6, r8}`, neither branching nor writing r0 or r4; at the bare thunk it is `bx lr`,
# so its return breakpoint is put at the caller's return address in lr instead of site + 8.
# Output is game state: build/oracle/, never git.
import gdb, time, os
OUT = os.environ["TRACE_OUT"]; LIMIT = int(os.environ.get("TRACE_LIMIT", "1500"))
sites = [l.split() for l in open(os.environ["TRACE_SITES"])]
f = open(OUT, "w"); n = [0]; t0 = [0.0]
TLS_LO, TLS_HI = 0x1ff82000, 0x1ffa0000
BX_LR = 0xe12fff1e
pending = {}
def reg(r): return int(gdb.parse_and_eval("$" + r)) & 0xffffffff
def word(a):
    return int.from_bytes(bytes(gdb.selected_inferior().read_memory(a, 4)), "little")
def is_cmdbuf(a):
    # A thread-local block is 0x200 bytes (3dbrew "Thread Local Storage"; guest.h), so the
    # command buffer at TLS + 0x80 is in the TLS area with the low nine bits 0x80.
    return TLS_LO <= a < TLS_HI and (a & 0x1ff) == 0x80
def cmd_buffer(site, regs, sp, next_is_bx_lr):
    hits = sorted(set(v for v in regs if is_cmdbuf(v)))
    if len(hits) == 1:
        return hits[0], None
    if len(hits) > 1:
        return None, "more than one register holds TLS + 0x80 at site 0x%08x" % site
    if next_is_bx_lr:
        a = word(sp + 4)
        if is_cmdbuf(a):
            return a, None
        return None, "the stack word at [sp, #4] is 0x%08x, not TLS + 0x80, at site 0x%08x" % (a, site)
    return None, "cannot locate the TLS + 0x80 command buffer at site 0x%08x" % site
def stop_by_name(msg):
    line = "# azahar-svctrace: STOP " + msg
    f.write(line + "\n"); f.flush()
    gdb.write(line + "\n")
def write_ret(th, site, r0, cmd):
    line = "ret th=%d site=%08x r0=%08x" % (th, site, r0)
    line += " reply=" + ",".join("%08x" % word(cmd + 4 * i) for i in range(4))
    f.write(line + "\n")
class Entry(gdb.Breakpoint):
    def __init__(self, addr, imm):
        super().__init__("*0x" + addr, internal=True)
        self.imm = imm; self.addr = int(addr, 16); self.bx_lr = word(self.addr + 4) == BX_LR
    def stop(self):
        th = gdb.selected_thread().num
        r = [reg("r%d" % i) for i in range(6)]
        pc = reg("pc")
        line = "svc 0x%02x th=%d r0=%08x r1=%08x r2=%08x r3=%08x r4=%08x lr=%08x site=%08x" % (
            self.imm, th, *r[:5], reg("lr"), pc)
        if self.imm == 0x32:
            cmd, why = cmd_buffer(self.addr, [reg("r%d" % i) for i in range(13)], reg("sp"),
                                  self.bx_lr)
            if cmd is None:
                stop_by_name(why); return True
            line += " cmd=" + ",".join("%08x" % word(cmd + 4 * i) for i in range(4))
            pending[th] = (self.addr, cmd)
        f.write(line + "\n"); n[0] += 1
        at_limit = n[0] >= LIMIT
        if self.imm == 0x32 and self.bx_lr and not at_limit:
            CallerReturn(reg("lr"), th)
        return at_limit
class Return(gdb.Breakpoint):
    def __init__(self, addr):
        super().__init__("*0x%x" % (int(addr, 16) + 8), internal=True)
    def stop(self):
        th = gdb.selected_thread().num
        entry = pending.pop(th, None)
        if entry is not None:
            site, cmd = entry
            write_ret(th, site, reg("r0"), cmd)
        return False
class CallerReturn(gdb.Breakpoint):
    def __init__(self, addr, th):
        super().__init__("*0x%x" % addr, internal=True)
        self.th = th
    def stop(self):
        self.delete()
        th = gdb.selected_thread().num
        entry = pending.pop(th, None)
        if entry is None and self.th != th:
            entry = pending.pop(self.th, None)
            th = self.th
        if entry is not None:
            site, cmd = entry
            write_ret(th, site, reg("r0"), cmd)
        return False
gdb.execute("set pagination off"); gdb.execute("set architecture arm")
gdb.execute("target remote 127.0.0.1:24689")
for a, imm in sites:
    Entry(a, int(imm, 16))
    if int(imm, 16) == 0x32 and word(int(a, 16) + 4) != BX_LR: Return(a)
t0[0] = time.time()
try:
    gdb.execute("continue")
except gdb.error as e:
    f.write("# gdb error: %s\n" % e)
f.write("# %d svc entries in %.2f s wall\n" % (n[0], time.time() - t0[0])); f.close()
gdb.execute("detach")
