#include "guest_test.h"

// WaitSynchronizationN with a timeout ends when the virtual clock reaches now + timeout,
// answering 0x09401BFE ("Timeout occurred with svcWaitSynchronization*, when timeout is not ~0",
// 3dbrew "SVC", https://www.3dbrew.org/wiki/SVC, Kernel error-codes). Each service call is one
// step of 268 ticks (runtime/hle/threads.cpp, kTicksPerCall); 1 ms is 268111.856 ticks, 268112
// rounded up; 100 us is 26812, as a sleep's (t_clock_sleep_wake).
#define TIMEOUT 0x09401BFEu
static uint64_t stack_low[256];
static volatile uint32_t low_calls, low_signal_at, low_event;

static uint64_t tick(void) {                           // svc 0x28 GetSystemTick
  struct Regs t = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x28, &t);
  return ((uint64_t)t.r[1] << 32) | t.r[0];
}
static uint32_t new_event(void) {                      // CreateEvent, ONESHOT
  struct Regs e = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x17, &e);
  return e.r[1];
}
static struct Regs wait1(uint32_t* h, uint32_t ns_lo, uint32_t ns_hi) {   // one handle, any
  struct Regs w = {{ns_lo, (uint32_t)h, 1, 0, ns_hi, 0}};
  svc_call(0x25, &w);
  return w;
}
// Low (0x31): calls GetSystemTick in a loop; at its call low_signal_at (if not 0) it signals
// low_event.
static void low(uint32_t arg) {
  (void)arg;
  for (;;) {
    tick();
    low_calls = low_calls + 1;
    if (low_signal_at != 0 && low_calls == low_signal_at) {
      struct Regs s = {{low_event, 0, 0, 0, 0, 0}};
      svc_call(0x18, &s);                             // SignalEvent: main outranks low, runs
    }
  }
}

void test_main(void) {
  uint32_t e = new_event();
  // A timeout of 0 with nothing signalled: the timeout at once, the clock moved by the step only.
  uint64_t a = tick();
  struct Regs w = wait1(&e, 0, 0);
  CHECK(w.r[0] == TIMEOUT);
  CHECK(w.r[1] == (uint32_t)&e);                      // r1 as passed (ASSUMPTION, svc_sync.cpp)
  CHECK(tick() == a + 2u * 268u);
  // 1 ms with no other thread: the clock jumps to the deadline (no VBlank can be raised here).
  a = tick();
  w = wait1(&e, 1000000, 0);
  CHECK(w.r[0] == TIMEOUT);
  CHECK(tick() == a + 268u + 268112u + 268u);
  // A signalled event returns at once, timeout or not.
  struct Regs s = {{e, 0, 0, 0, 0, 0}};
  svc_call(0x18, &s);
  w = wait1(&e, 1000000, 0);
  CHECK(w.r[0] == 0 && w.r[1] == 0);
  // 100 us while low runs: low's steps bring the clock to the deadline; main wakes inside low's
  // 101st call, before that call returns to low.
  struct Regs c = {{0x31, (uint32_t)low, 0, (uint32_t)(stack_low + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);                                 // CreateThread, lower priority: ready
  CHECK(c.r[0] == 0 && low_calls == 0);
  a = tick();
  w = wait1(&e, 100000, 0);
  CHECK(w.r[0] == TIMEOUT);
  CHECK(low_calls == 100);
  CHECK(tick() == a + 268u + 101u * 268u + 268u);
  // Signalled before the timeout: success with the index, and the timeout is gone. Low signals
  // at its call 10 (of 100 to the deadline); main then waits with no timeout on f, which low
  // signals at its call 300, long past the first deadline.
  uint32_t f = new_event();
  low_event = e;
  low_signal_at = low_calls + 10;
  w = wait1(&e, 100000, 0);
  CHECK(w.r[0] == 0 && w.r[1] == 0);
  CHECK(low_calls == low_signal_at);
  low_event = f;
  low_signal_at = low_calls + 300;
  w = wait1(&f, 0xFFFFFFFFu, 0xFFFFFFFFu);
  CHECK(w.r[0] == 0 && w.r[1] == 0);
  CHECK(low_calls == low_signal_at);                  // not woken at the old deadline
  PASS("wait_timeout");
}
