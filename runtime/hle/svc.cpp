// Service-call dispatch. Every guest `svc N` arrives here with the thread's registers in
// *cpu, whether it came through a rewritten site (entry.s) or the seccomp net (trap.cpp).
// A handler reads its arguments from cpu->r[] and writes its results back into cpu->r[];
// every register it does not write returns to the game unchanged.
#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <ucontext.h>
#include <unistd.h>

#include "../guest/guest.h"
#include "ipc.h"
#include "svc_handlers.h"
#include "threads.h"

void hle_init() {
  // The configuration page and the shared page are writable while this runs.
  // Configuration memory +0x40, APPMEMALLOC: the total memory the application may allocate
  // (3dbrew "Configuration Memory"). 64 MiB is the size of the application region on a
  // retail original 3DS (3dbrew "Memory layout").
  *reinterpret_cast<uint32_t*>(kConfigPage + 0x40) = 0x04000000;
  // Shared page DATETIME_0 at +0x20 (3dbrew "Configuration Memory"): u64 milliseconds
  // since 1900-01-01, u64 system tick at
  // which that was written, u32 0x0FFB0FF0 (the tick rate), three u32 zero. The selector at
  // +0 (bit 0) stays 0, so the game reads this slot. A value written once against the virtual
  // clock (tick 0 at process start) keeps the date right as the clock moves. The start date
  // is 2026-01-01.
  constexpr uint64_t kDaysTo2026 = 126ull * 365 + 31;  // 1900-01-01 to 2026-01-01; 31 leap years
  volatile uint32_t* dt = reinterpret_cast<volatile uint32_t*>(kSharedPage + 0x20);
  const uint64_t ms = kDaysTo2026 * 86400000ull;
  dt[0] = uint32_t(ms);
  dt[1] = uint32_t(ms >> 32);
  dt[2] = 0;  // tick at update: the virtual clock's start
  dt[3] = 0;
  dt[4] = 0x0FFB0FF0;  // 268,111,856: the tick rate, the divisor the reader uses
  gsp_vram_map();
  threads_init();
}

void hle_stop(const char* format, ...) {
  va_list args;
  va_start(args, format);
  fputs("guest: STOP ", stderr);
  vfprintf(stderr, format, args);
  fputc('\n', stderr);
  va_end(args);
  capture_exit_code(3);
  exit(3);
}

// Reached from entry.s (guest_return_trap) when a guest thread, the main thread included,
// returns from its entry function instead of calling ExitThread. The reference gives a new
// thread only sp and r0, so where such a return goes on a 3DS is unknown: stop.
extern "C" [[noreturn]] void guest_thread_returned(uint32_t entry) {
  hle_stop("guest thread returned from its entry 0x%08x", unsigned(entry));
}

// svc 0x03 ExitProcess: no arguments, does not return.
void svc_exit_process(GuestCpu*) {
  fprintf(stderr, "guest: EXIT ExitProcess\n");
  capture_exit_code(0);
  exit(0);
}

// svc 0x3D OutputDebugString(const char* text, s32 length): no result.
// The pointer comes from the game, so it is range-checked before it is read.
void svc_output_debug_string(GuestCpu* cpu) {
  const uint32_t text = cpu->r[0], length = cpu->r[1];
  if (length > 4096 || !guest_range_ok(text, length)) {
    fprintf(stderr, "guest: OutputDebugString with a bad range 0x%08x+0x%x\n", unsigned(text),
            unsigned(length));
    return;
  }
  fprintf(stderr, "debug: %.*s\n", int(length), reinterpret_cast<const char*>(text));
}

// svc 0x28 GetSystemTick. In: nothing. Out: r0 ticks low, r1 ticks high, no result code.
// "the total CPU ticks elapsed since the CPU was powered-on" (3dbrew "SVC",
// https://www.3dbrew.org/wiki/SVC); the counter runs at 268,111,856 Hz on an original 3DS
// (3dbrew "Hardware", https://www.3dbrew.org/wiki/Hardware). The count is virtual, not host
// time; threads.cpp keeps it.
void svc_get_system_tick(GuestCpu* cpu) {
  const uint64_t ticks = threads_system_tick();
  cpu->r[0] = uint32_t(ticks);
  cpu->r[1] = uint32_t(ticks >> 32);
}

namespace {
struct Entry {
  const char* name;
  void (*handler)(GuestCpu*);
};
const Entry kSvc[0x80] = {
#define SVC(number, name, fn) [number] = {#name, fn},
#define SVC_TODO(number, name) [number] = {#name, nullptr},
#include "svc_list.inc"
#undef SVC
#undef SVC_TODO
};

// With --boundary the line written per call (line-buffered stderr: one write() each) is kept
// in a ring in memory instead and the last kSvcKept are written at exit, in the same format:
// what a stop's diagnosis reads. Host runs, without --boundary, print each line as before. The
// ring needs no lock: exactly one guest thread runs, and makes service calls, at a time
// (threads.cpp), and the exit that writes it is that thread's.
constexpr uint32_t kSvcKept = 64;
struct SvcCall {
  uint32_t svc, r[5], lr, site;
};
SvcCall g_svc_kept[kSvcKept];
uint64_t g_svc_calls = 0;
bool g_svc_in_memory = false;
FILE* g_svc_trace = nullptr;   // --svc-trace

const char* svc_name(uint32_t svc) {
  return svc == kSvcPollYield ? "PollYield"
         : svc < 0x80 && kSvc[svc].name ? kSvc[svc].name
                                        : "unknown";
}

void svc_line(const SvcCall& c) {
  fprintf(stderr, "svc 0x%02x %s r0=%08x r1=%08x r2=%08x r3=%08x r4=%08x lr=%08x site=%08x\n",
          unsigned(c.svc), svc_name(c.svc), unsigned(c.r[0]), unsigned(c.r[1]), unsigned(c.r[2]),
          unsigned(c.r[3]), unsigned(c.r[4]), unsigned(c.lr), unsigned(c.site));
}

// The ring is written with write(2) from a formatted stack buffer, no stdio and no allocation,
// so that a fatal signal's handler can write it too (man7.org signal-safety(7),
// https://man7.org/linux/man-pages/man7/signal-safety.7.html: write, raise and sigaction are
// async-signal-safe; fprintf is not). The bytes are those svc_line() prints.
struct Out {
  char b[160];
  unsigned n = 0;
  void str(const char* s) {
    while (*s != 0 && n < sizeof b) b[n++] = *s++;
  }
  void hex(uint32_t v, unsigned width) {   // %0<width>x: at least width digits
    char d[8];
    unsigned k = 0;
    do d[k++] = "0123456789abcdef"[v & 15u], v >>= 4;
    while (v != 0);
    while (k < width) d[k++] = '0';
    while (k > 0 && n < sizeof b) b[n++] = d[--k];
  }
  void dec(uint64_t v) {   // %llu
    char d[20];
    unsigned k = 0;
    do d[k++] = char('0' + v % 10), v /= 10;
    while (v != 0);
    while (k > 0 && n < sizeof b) b[n++] = d[--k];
  }
  void flush() {
    for (unsigned at = 0; at < n;) {
      const ssize_t w = write(2, b + at, n - at);
      if (w < 0 && errno == EINTR) continue;
      if (w <= 0) break;   // nothing more can reach the log
      at += unsigned(w);
    }
    n = 0;
  }
};

// Written once, by whichever end comes first: the atexit handler, an _exit path
// (svc_kept_flush), or a fatal signal (on_fatal). A signal that arrives while it is being
// written finds the flag set and does not write it again.
volatile sig_atomic_t g_svc_kept_written = 0;

void svc_kept_write_raw() {
  if (!g_svc_in_memory || g_svc_kept_written) return;
  g_svc_kept_written = 1;
  const uint64_t calls = g_svc_calls;
  const uint64_t n = calls < kSvcKept ? calls : kSvcKept;
  Out o;
  o.str("svc: the last "), o.dec(n), o.str(" of "), o.dec(calls);
  o.str(" calls (kept in memory with --boundary):\n");
  o.flush();
  static const char* const kReg[5] = {" r0=", " r1=", " r2=", " r3=", " r4="};
  for (uint64_t k = calls - n; k < calls; ++k) {
    const SvcCall& c = g_svc_kept[k % kSvcKept];
    o.str("svc 0x"), o.hex(c.svc, 2), o.str(" "), o.str(svc_name(c.svc));
    for (int i = 0; i < 5; ++i) o.str(kReg[i]), o.hex(c.r[i], 8);
    o.str(" lr="), o.hex(c.lr, 8), o.str(" site="), o.hex(c.site, 8), o.str("\n");
    o.flush();
  }
}

void svc_kept_write() {
  if (!g_svc_in_memory) return;   // without --boundary nothing here touches stderr
  fflush(stderr);   // what stdio still holds goes first, as it did when the ring used fprintf
  svc_kept_write_raw();
}

// The fatal signals a run can end by and a handler can catch. The handler writes the ring,
// restores the action that was there before (the default: fatal_install only replaces a
// default action) and lets the signal end the process as it would have. A fault (one of
// SIGSEGV, SIGBUS, SIGILL, SIGFPE and SIGTRAP with a fault's si_code: > 0 and not SI_KERNEL,
// man7.org sigaction(2), https://man7.org/linux/man-pages/man2/sigaction.2.html) runs its
// instruction again when the handler returns and faults under the old action; every other one
// is raised again, blocked until the handler returns. SIGINT, SIGHUP, SIGTERM, SIGQUIT and
// SIGABRT are not fault signals, so one of them sent by the kernel with a positive si_code is
// not a fault and is raised again (tests/guest/sigio-send.py drives such a signal through
// F_SETSIG, which passes extra siginfo, man7.org F_SETSIG(2const),
// https://man7.org/linux/man-pages/man2/F_SETSIG.2const.html; the default action ends the
// process, man7.org signal(7), https://man7.org/linux/man-pages/man7/signal.7.html: "Term",
// "Core").
// ASSUMPTION: the device kernel reports a signal sent through F_SETSIG for a fault signal
// with a si_code that is not a fault code (<= 0 or SI_KERNEL); flips if it sends a positive
// si_code other than SI_KERNEL there, which would be taken for a fault.
// The exit status stays the signal's (139 SIGSEGV, 134 SIGABRT, 143 SIGTERM). SIGKILL and
// SIGSTOP cannot be caught, blocked or ignored (man7.org signal(7)): a run killed by SIGKILL
// writes nothing.
constexpr int kFatal[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGTRAP,
                          SIGABRT, SIGTERM, SIGINT, SIGHUP, SIGQUIT};
struct sigaction g_fatal_old[NSIG];

// A data abort - SIGSEGV or SIGBUS with a fault's si_code - is named before anything else, in
// the form of hle_stop's line and with write(2) only (man7.org signal-safety(7)):
//   guest: STOP data abort at pc 0x<pc> (guest code|host code), address 0x<si_addr>,
//          lr 0x<lr>, thread slot <n> (SIGSEGV|SIGBUS)
// pc and lr are the faulting context's (ucontext, as trap.cpp reads them); the address is the
// kernel's si_addr (man7.org sigaction(2): SIGILL, SIGFPE, SIGSEGV, SIGBUS and SIGTRAP fill
// si_addr with the address of the fault); the slot is thread_current_slot_or_none(): 0 for the
// main thread, -1 when no guest thread owns the lock (before threads_init() or while the
// scheduler is idle). "guest code" is a pc in kGuestBase..kGuestEnd (the
// game's or a test program's instruction); "host code" is the loader's or the HLE's own. The
// exit status stays the signal's (139 for SIGSEGV, 135 for SIGBUS), so the process still dies
// by the signal; only the line is new. The kept svc lines (--boundary) follow it.
void fault_line(int sig, const siginfo_t* info, const void* raw) {
  const ucontext_t* uc = static_cast<const ucontext_t*>(raw);
  const uint32_t pc = uc != nullptr ? uint32_t(uc->uc_mcontext.arm_pc) : 0;
  const uint32_t lr = uc != nullptr ? uint32_t(uc->uc_mcontext.arm_lr) : 0;
  const uint32_t addr = uint32_t(reinterpret_cast<uintptr_t>(info->si_addr));
  const int slot = thread_current_slot_or_none();
  Out o;
  o.str("guest: STOP data abort at pc 0x"), o.hex(pc, 8);
  o.str(pc >= kGuestBase && pc < kGuestEnd ? " (guest code)" : " (host code)");
  o.str(", address 0x"), o.hex(addr, 8), o.str(", lr 0x"), o.hex(lr, 8);
  o.str(", thread slot ");
  if (slot < 0) o.str("-1");
  else o.dec(uint64_t(slot));
  o.str(sig == SIGSEGV ? " (SIGSEGV)\n" : " (SIGBUS)\n");
  o.flush();
}

void on_fatal(int sig, siginfo_t* info, void* raw) {
  const int saved = errno;
  const bool fault_signal =
      sig == SIGSEGV || sig == SIGBUS || sig == SIGILL || sig == SIGFPE || sig == SIGTRAP;
  const bool fault =
      fault_signal && info != nullptr && info->si_code > 0 && info->si_code != SI_KERNEL;
  if (fault && (sig == SIGSEGV || sig == SIGBUS)) fault_line(sig, info, raw);
  svc_kept_write_raw();
  sigaction(sig, &g_fatal_old[sig], nullptr);
  if (!fault) raise(sig);
  errno = saved;
}

// The action on_fatal has for every signal it catches (one place, so that the fault install and
// svc_trace_in_memory install the same one). Installed only over a default action: an ignored
// signal stays ignored and a handler already there is not replaced.
void fatal_install(int sig) {
  struct sigaction sa{};
  sa.sa_sigaction = on_fatal;
  // SA_ONSTACK: on the thread's signal stack (trap.cpp for the main thread, threads.cpp for the
  // others), never the guest stack. The other fatal signals wait while it runs.
  sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
  sigemptyset(&sa.sa_mask);
  for (int s : kFatal) sigaddset(&sa.sa_mask, s);
  struct sigaction old{};
  if (sigaction(sig, nullptr, &old) != 0) return;
  // main.cpp calls the installs before the capture's write tracking is installed, which keeps
  // this handler as its "action before ours" for SIGSEGV and goes to it for every fault that is
  // not its own (capture.cpp).
  if ((old.sa_flags & SA_SIGINFO) != 0 || old.sa_handler != SIG_DFL) return;
  g_fatal_old[sig] = old;
  sigaction(sig, &sa, nullptr);
}
}  // namespace

void fault_stop_install() {
  fatal_install(SIGSEGV);
  fatal_install(SIGBUS);
}

void svc_trace_in_memory() {
  if (g_svc_in_memory) return;
  g_svc_in_memory = true;
  atexit(svc_kept_write);
  // SIGSEGV and SIGBUS already have on_fatal from fault_stop_install (main.cpp calls it first):
  // fatal_install leaves a handler already there, so they keep it, and it writes the ring too.
  for (int sig : kFatal) fatal_install(sig);
}

void svc_kept_flush() {
  svc_kept_write();
  if (g_svc_trace != nullptr) fflush(g_svc_trace);   // the same _exit paths
}

namespace {
// One line per call in the format tools/azahar-svctrace.py writes: th= is the slot + 1, so
// the main thread is 1 as in Azahar's GDB stub. At 0x32 the request is the thread-local block
// +0x80 (3dbrew "IPC", https://www.3dbrew.org/wiki/IPC, and "Thread Local Storage",
// https://www.3dbrew.org/wiki/Thread_Local_Storage; svc_ipc.cpp reads it there).
void svc_trace_entry(const GuestCpu* cpu) {
  fprintf(g_svc_trace, "svc 0x%02x th=%u r0=%08x r1=%08x r2=%08x r3=%08x r4=%08x lr=%08x site=%08x",
          unsigned(cpu->svc), unsigned(thread_current_slot() + 1), unsigned(cpu->r[0]),
          unsigned(cpu->r[1]), unsigned(cpu->r[2]), unsigned(cpu->r[3]), unsigned(cpu->r[4]),
          unsigned(cpu->lr), unsigned(cpu->svc_site));
  if (cpu->svc == 0x32) {
    const uint32_t* w = reinterpret_cast<const uint32_t*>(cpu->guest_tls + 0x80);
    fprintf(g_svc_trace, " cmd=%08x,%08x,%08x,%08x", unsigned(w[0]), unsigned(w[1]),
            unsigned(w[2]), unsigned(w[3]));
  }
  fputc('\n', g_svc_trace);
}

void svc_trace_return(const GuestCpu* cpu, uint32_t site) {
  const uint32_t* w = reinterpret_cast<const uint32_t*>(cpu->guest_tls + 0x80);
  fprintf(g_svc_trace, "ret th=%u site=%08x r0=%08x reply=%08x,%08x,%08x,%08x\n",
          unsigned(thread_current_slot() + 1), unsigned(site), unsigned(cpu->r[0]), unsigned(w[0]),
          unsigned(w[1]), unsigned(w[2]), unsigned(w[3]));
}
}  // namespace

bool svc_trace_file_set(const char* path) {
  if (g_svc_trace != nullptr || path == nullptr || *path == '\0') return false;
  g_svc_trace = fopen(path, "w");
  return g_svc_trace != nullptr;   // exit() flushes it; a fatal signal loses its buffered tail
}

extern "C" void svc_dispatch(GuestCpu* cpu) {
  static const Entry kPollYield = {"PollYield", [](GuestCpu*) { threads_poll_yield(); }};
  const Entry& e = cpu->svc == kSvcPollYield ? kPollYield : kSvc[cpu->svc & 0x7Fu];
  const char* name = svc_name(cpu->svc);
  const SvcCall call = {cpu->svc, {cpu->r[0], cpu->r[1], cpu->r[2], cpu->r[3], cpu->r[4]},
                        cpu->lr, cpu->svc_site};
  if (g_svc_in_memory) g_svc_kept[g_svc_calls++ % kSvcKept] = call;
  else svc_line(call);
  if ((cpu->svc >= 0x80 && cpu->svc != kSvcPollYield) || e.handler == nullptr) {
    // Stop instead of guessing a return value: a wrong answer here surfaces thousands of
    // instructions later as a crash nobody can trace back.
    hle_stop("unimplemented svc 0x%02x %s at site 0x%08x", unsigned(cpu->svc), name,
             unsigned(cpu->svc_site));
  }
  if (g_svc_trace != nullptr) svc_trace_entry(cpu);
  threads_clock_step();   // every call moves the virtual clock and wakes due sleepers
  const uint32_t number = cpu->svc, site = cpu->svc_site;
  e.handler(cpu);
  // SendSyncRequest answers at once, on the same thread (svc_ipc.cpp): its reply is in place.
  if (g_svc_trace != nullptr && number == 0x32) svc_trace_return(cpu, site);
  threads_preempt();   // a higher-priority thread made ready by this call runs first
}
