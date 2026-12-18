#include "guest_test.h"

// svc 0x24 WaitSynchronization1: r0 is the waitable handle and r2-r3 are the s64 timeout in
// nanoseconds (3dbrew "Kernel ABI", https://www.3dbrew.org/wiki/Kernel_ABI, row 0x24); r0 is the
// result. Waitable kinds match WaitSynchronizationN: events, threads, semaphores and mutexes
// (3dbrew "Multi-threading", https://www.3dbrew.org/wiki/Multi-threading, Synchronization).
// The timeout returns 0x09401BFE (3dbrew "SVC", https://www.3dbrew.org/wiki/SVC, Kernel
// error-codes).
#define TIMEOUT 0x09401BFEu
#define INVALID_HANDLE 0xD8E007F7u
// ticks_from_ns(2^32 + 1000000) in runtime/hle/threads.cpp: 4 * 268111856 +
// ceil((295967296 * 268111856) / 1000000000).
#define WAIT_TIMEOUT_TICKS 1151799766ull
static uint64_t stack_exit[256];

static uint64_t tick(void) {                           // svc 0x28 GetSystemTick
  struct Regs t = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x28, &t);
  return ((uint64_t)t.r[1] << 32) | t.r[0];
}
static uint32_t new_event(uint32_t reset_type) {       // svc 0x17 CreateEvent
  struct Regs e = {{0, reset_type, 0, 0, 0, 0}};
  svc_call(0x17, &e);
  CHECK(e.r[0] == 0);
  return e.r[1];
}
static struct Regs wait1(uint32_t handle, uint32_t timeout_lo, uint32_t timeout_hi) {
  struct Regs w = {{handle, 0, timeout_lo, timeout_hi, 0, 0}};
  svc_call(0x24, &w);
  return w;
}
static void exits(uint32_t arg) {                      // priority 0x31
  (void)arg;
  struct Regs x = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x09, &x);                                  // ExitThread
  for (;;) {
  }
}

void test_main(void) {
  // The old stop case: the current-thread alias with timeout 0 is not signalled, so it times out
  // at once instead of stopping for an unimplemented handler.
  struct Regs self = wait1(0xFFFF8000u, 0, 0);
  CHECK(self.r[0] == TIMEOUT);

  // A signalled STICKY event succeeds.
  uint32_t sticky = new_event(1);                      // STICKY
  struct Regs s = {{sticky, 0, 0, 0, 0, 0}};
  svc_call(0x18, &s);                                  // SignalEvent
  CHECK(s.r[0] == 0);
  struct Regs ok = wait1(sticky, 0xFFFFFFFFu, 0xFFFFFFFFu);
  CHECK(ok.r[0] == 0);

  // An unsignalled event with timeout 0 times out at once.
  uint32_t unsignalled = new_event(0);                 // ONESHOT
  struct Regs zero = wait1(unsignalled, 0, 0);
  CHECK(zero.r[0] == TIMEOUT);

  // A positive timeout expires on the virtual clock. The timeout is 2^32 + 1000000 ns, so both
  // r2 (low) and r3 (high) contribute; the clock jumps to the deadline as in t_wait_timeout.
  uint64_t a = tick();
  struct Regs positive = wait1(unsignalled, 1000000u, 1u);
  CHECK(positive.r[0] == TIMEOUT);
  CHECK(tick() == a + 268ull + WAIT_TIMEOUT_TICKS + 268ull);

  // Waiting on a thread that exits succeeds: the lower-priority thread runs only while main
  // blocks, then ExitThread makes its object signalled and wakes main.
  struct Regs c = {{0x31, (uint32_t)exits, 0, (uint32_t)(stack_exit + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);                                  // CreateThread
  CHECK(c.r[0] == 0 && c.r[1] != 0);
  struct Regs thread = wait1(c.r[1], 0xFFFFFFFFu, 0xFFFFFFFFu);
  CHECK(thread.r[0] == 0);

  // An invalid handle returns 0xD8E007F7 instead of stopping.
  struct Regs bad = wait1(0x12345678u, 0xFFFFFFFFu, 0xFFFFFFFFu);
  CHECK(bad.r[0] == INVALID_HANDLE);
  PASS("wait_sync1");
}
