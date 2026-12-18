# Trace the game's svc calls through Azahar's GDB stub.
# Start the installed, unmodified Azahar with its stub:
#   flatpak run --user --socket=x11 --env=QT_QPA_PLATFORM=xcb org.azahar_emu.Azahar -g 24689 <rom.cci>
# then: TRACE_SITES=<file of "addr imm" lines> TRACE_OUT=build/oracle/<name>.txt TRACE_LIMIT=<n> \
#   gdb -batch -nx -x tools/azahar-svctrace.py
# The sites are the game's own svc instructions: `python3 tools/trace-diff.py sites <our trace>`
# lists those our guest's --svc-trace reached. The lines are those of the guest's --svc-trace
# (runtime/hle/svc.cpp): svc, gdb thread, r0-r4, lr, site, and at SendSyncRequest the first four
# words of the request at r4 (ASSUMPTION: every SendSyncRequest wrapper keeps the TLS command
# buffer at TLS + 0x80 in r4; flips if a wrapper uses another register); a ret line after each
# with r0 and the reply's words. Output is game state: build/oracle/, never git.
import gdb, time, os
OUT = os.environ["TRACE_OUT"]; LIMIT = int(os.environ.get("TRACE_LIMIT", "1500"))
sites = [l.split() for l in open(os.environ["TRACE_SITES"])]
f = open(OUT, "w"); n = [0]; t0 = [0.0]
def reg(r): return int(gdb.parse_and_eval("$" + r)) & 0xffffffff
def word(a):
    return int.from_bytes(bytes(gdb.selected_inferior().read_memory(a, 4)), "little")
class Entry(gdb.Breakpoint):
    def __init__(self, addr, imm):
        super().__init__("*0x" + addr, internal=True); self.imm = imm
    def stop(self):
        th = gdb.selected_thread().num
        r = [reg("r%d" % i) for i in range(5)]
        line = "svc 0x%02x th=%d r0=%08x r1=%08x r2=%08x r3=%08x r4=%08x lr=%08x site=%08x" % (
            self.imm, th, *r, reg("lr"), reg("pc"))
        if self.imm == 0x32 and 0x1ff80000 <= r[4] < 0x1ffa0000:
            line += " cmd=" + ",".join("%08x" % word(r[4] + 4 * i) for i in range(4))
        f.write(line + "\n"); n[0] += 1
        return n[0] >= LIMIT
# The reply is read two instructions after the svc, not one: a request Azahar answers later
# reports site + 4 while gdb steps over the entry breakpoint, before the reply is written.
# ASSUMPTION: the instruction after each SendSyncRequest neither branches nor writes r0 or r4;
# flips if a site's does.
class Return(gdb.Breakpoint):
    def __init__(self, addr):
        super().__init__("*0x%x" % (int(addr, 16) + 8), internal=True)
    def stop(self):
        r0, r4 = reg("r0"), reg("r4")
        line = "ret th=%d site=%08x r0=%08x" % (gdb.selected_thread().num, reg("pc") - 8, r0)
        if 0x1ff80000 <= r4 < 0x1ffa0000:
            line += " reply=" + ",".join("%08x" % word(r4 + 4 * i) for i in range(4))
        f.write(line + "\n")
        return False
gdb.execute("set pagination off"); gdb.execute("set architecture arm")
gdb.execute("target remote 127.0.0.1:24689")
for a, imm in sites:
    Entry(a, int(imm, 16))
    if int(imm, 16) == 0x32: Return(a)
t0[0] = time.time()
try:
    gdb.execute("continue")
except gdb.error as e:
    f.write("# gdb error: %s\n" % e)
f.write("# %d svc entries in %.2f s wall\n" % (n[0], time.time() - t0[0])); f.close()
gdb.execute("detach")
