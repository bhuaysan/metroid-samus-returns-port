// Service-call dispatch. Every guest `svc N` arrives here with the thread's registers in
// *cpu, whether it came through a rewritten site (entry.s) or the seccomp net (trap.cpp).
// A handler reads its arguments from cpu->r[] and writes its results back into cpu->r[];
// every register it does not write returns to the game unchanged.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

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

void svc_line(uint32_t svc, const char* name, const GuestCpu* cpu) {
  fprintf(stderr, "svc 0x%02x %s r0=%08x r1=%08x r2=%08x r3=%08x r4=%08x lr=%08x site=%08x\n",
          unsigned(svc), name, unsigned(cpu->r[0]), unsigned(cpu->r[1]), unsigned(cpu->r[2]),
          unsigned(cpu->r[3]), unsigned(cpu->r[4]), unsigned(cpu->lr), unsigned(cpu->svc_site));
}

FILE* g_svc_trace = nullptr;   // --svc-trace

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
  return g_svc_trace != nullptr;   // exit() flushes it
}

extern "C" void svc_dispatch(GuestCpu* cpu) {
  static const Entry kPollYield = {"PollYield", [](GuestCpu*) { threads_poll_yield(); }};
  const Entry& e = cpu->svc == kSvcPollYield ? kPollYield : kSvc[cpu->svc & 0x7Fu];
  const char* name = (cpu->svc < 0x80 || cpu->svc == kSvcPollYield) && e.name ? e.name : "unknown";
  svc_line(cpu->svc, name, cpu);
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
