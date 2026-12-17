#include "guest_test.h"

// A sleeping thread wakes when the virtual clock reaches its wake time. While another thread is
// ready, only that thread's service calls move the clock, 268 ticks each (runtime/hle/threads.cpp,
// kTicksPerCall): main (priority 0x30) sleeps 100 us = 26811.1856 ticks, 26812 rounded up, from
// its count after the sleep's own step; low (0x31) runs and calls GetSystemTick in a loop. Its
// 101st call reaches the wake time (100 x 268 = 26800 is short of it), so main becomes ready and
// runs at once, before that call returns to low.
static uint64_t stack_low[256];
static volatile uint32_t low_calls;

static uint64_t tick(void) {                           // svc 0x28 GetSystemTick
  struct Regs t = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x28, &t);
  return ((uint64_t)t.r[1] << 32) | t.r[0];
}
static void low(uint32_t arg) {
  (void)arg;
  for (;;) {
    tick();
    low_calls = low_calls + 1;
  }
}

void test_main(void) {
  struct Regs c = {{0x31, (uint32_t)low, 0, (uint32_t)(stack_low + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);                                 // CreateThread, lower priority: ready
  CHECK(c.r[0] == 0 && low_calls == 0);
  const uint64_t a = tick();
  struct Regs s = {{100000, 0, 0, 0, 0, 0}};
  svc_call(0x0A, &s);                                 // SleepThread 100 us: low runs
  CHECK(low_calls == 100);                            // main woke inside low's 101st call
  CHECK(tick() == a + 268u + 101u * 268u + 268u);     // the sleep's, low's 101, this one
  PASS("clock_sleep_wake");
}
