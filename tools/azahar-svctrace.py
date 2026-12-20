# Trace the game's svc calls through Azahar's GDB stub.
# Start the installed, unmodified Azahar with its stub:
#   flatpak run --user --socket=x11 --env=QT_QPA_PLATFORM=xcb org.azahar_emu.Azahar -g 24689 <rom.cci>
# then: TRACE_SITES=<file of "addr imm" lines> TRACE_OUT=build/oracle/<name>.txt TRACE_LIMIT=<n> \
#   gdb -batch -nx -x tools/azahar-svctrace.py
# The sites are the game's own svc instructions: `python3 tools/trace-diff.py sites <our trace>`
# lists those our guest's --svc-trace reached. The lines are those of the guest's --svc-trace
# (runtime/hle/svc.cpp): svc, gdb thread, r0-r4, lr, site, and at SendSyncRequest the first four
# words of the request and, on a ret line, r0 and the reply's four words.
# Where the SendSyncRequest wrappers keep TLS + 0x80 is recorded in docs/titles/msr.md
# section 14. The script reads whichever register holds TLS + 0x80; a site where no register
# holds it stops by name instead of reading a guessed address.
# The reply is read two instructions after the svc, not one: a request Azahar answers later
# reports site + 4 while gdb steps over the entry breakpoint, before the reply is written.
# Per docs/titles/msr.md section 14, at each site whose following instruction is not `bx lr`,
# that instruction neither branches nor writes r0; the return breakpoint at site + 8 relies on
# that. A site followed by `bx lr` is a leaf (this title has one, 0x002fd750): its callers store
# TLS + 0x80 at [sp, #4] before the call and the leaf does not move sp, so where no register
# holds it, that word is the command buffer (a word there that is not stops by name); its reply
# is read where it returns, at the caller's lr (a Thumb breakpoint when bit 0 is set), for the
# thread that sent it. gdb's Python API does not let stop() add a breakpoint, so the first entry
# from each caller stops, the loop below adds the return breakpoint there and continues. The
# wrapper registers and caller split for this title are recorded in docs/titles/msr.md
# section 14.
# Output is game state: build/oracle/, never git.
import gdb, time, os
OUT = os.environ["TRACE_OUT"]; LIMIT = int(os.environ.get("TRACE_LIMIT", "1500"))
sites = [l.split() for l in open(os.environ["TRACE_SITES"])]
f = open(OUT, "w"); n = [0]; t0 = [0.0]
TLS_LO, TLS_HI = 0x1ff82000, 0x1ffa0000
BX_LR = 0xe12fff1e
pending = {}   # thread -> (site, command buffer, the address where its reply is read)
returns = {}   # address -> the return breakpoint there
want = []      # caller lr values whose return breakpoint the loop below adds
ended = [False]  # the limit is reached or a STOP was written
def reg(r): return int(gdb.parse_and_eval("$" + r)) & 0xffffffff
def word(a):
    return int.from_bytes(bytes(gdb.selected_inferior().read_memory(a, 4)), "little")
def is_cmdbuf(a):
    # A thread-local block is 0x200 bytes (3dbrew "Thread Local Storage"; guest.h), so the
    # command buffer at TLS + 0x80 is in the TLS area with the low nine bits 0x80.
    return TLS_LO <= a < TLS_HI and (a & 0x1ff) == 0x80
def cmd_buffer(site, regs):
    hits = sorted(set(v for v in regs if is_cmdbuf(v)))
    if len(hits) == 1:
        return hits[0], None
    if len(hits) > 1:
        return None, "more than one register holds TLS + 0x80 at site 0x%08x" % site
    return None, "cannot locate the TLS + 0x80 command buffer at site 0x%08x" % site
def leaf_cmd_buffer(site, regs, sp):
    if any(is_cmdbuf(v) for v in regs):
        return cmd_buffer(site, regs)
    at = word(sp + 4)
    if is_cmdbuf(at):
        return at, None
    return None, ("neither a register nor [sp, #4] (0x%08x) holds TLS + 0x80 at the leaf site "
                  "0x%08x" % (at, site))
def stop_by_name(msg):
    line = "# azahar-svctrace: STOP " + msg
    f.write(line + "\n"); f.flush()
    gdb.write(line + "\n")
    ended[0] = True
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
        add = None
        if self.imm == 0x32:
            regs = [reg("r%d" % i) for i in range(13)]
            if self.bx_lr:
                cmd, why = leaf_cmd_buffer(self.addr, regs, reg("sp"))
            else:
                cmd, why = cmd_buffer(self.addr, regs)
            if cmd is None:
                stop_by_name(why); return True
            line += " cmd=" + ",".join("%08x" % word(cmd + 4 * i) for i in range(4))
            back = reg("lr") if self.bx_lr else self.addr + 8
            pending[th] = (self.addr, cmd, back & ~1)
            if (back & ~1) not in returns:
                add = back
        f.write(line + "\n"); n[0] += 1
        if n[0] >= LIMIT:
            ended[0] = True; return True
        if add is not None:
            want.append(add); return True
        return False
class Return(gdb.Breakpoint):
    # The reply of the request its thread sent last, read where that request returns.
    def __init__(self, at):
        super().__init__("*0x%x" % at, internal=True)
        self.at = at & ~1
    def stop(self):
        th = gdb.selected_thread().num
        entry = pending.get(th)
        if entry is not None and entry[2] == self.at:
            del pending[th]
            write_ret(th, entry[0], reg("r0"), entry[1])
        return False
gdb.execute("set pagination off"); gdb.execute("set architecture arm")
gdb.execute("target remote 127.0.0.1:24689")
for a, imm in sites:
    Entry(a, int(imm, 16))
    if int(imm, 16) == 0x32 and word(int(a, 16) + 4) != BX_LR:
        returns[int(a, 16) + 8] = Return(int(a, 16) + 8)
t0[0] = time.time()
try:
    while True:
        gdb.execute("continue")
        if ended[0] or not want:
            break
        while want:
            back = want.pop()
            if (back & ~1) not in returns:
                returns[back & ~1] = Return(back)
except gdb.error as e:
    f.write("# gdb error: %s\n" % e)
f.write("# %d svc entries in %.2f s wall\n" % (n[0], time.time() - t0[0])); f.close()
gdb.execute("detach")
