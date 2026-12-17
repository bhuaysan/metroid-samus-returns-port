#include "guest_test.h"

// GetSystemTick reads a virtual clock. It starts at 0, and every service call moves it on by 268
// ticks before its handler runs (runtime/hle/threads.cpp, kTicksPerCall; an ASSUMPTION there),
// so two calls never return the same count and a run is the same every time. A SleepThread with
// no other thread ready moves it on to the wake time: its count after its own step plus the time
// asked at 268,111,856 ticks per second (3dbrew "Hardware"), rounded up. SleepThread(0) adds
// only its step.
static uint64_t tick(void) {                           // svc 0x28 GetSystemTick
  struct Regs t = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x28, &t);
  return ((uint64_t)t.r[1] << 32) | t.r[0];
}
static void sleep_ns(uint32_t ns) {                   // svc 0x0A SleepThread
  struct Regs s = {{ns, 0, 0, 0, 0, 0}};
  svc_call(0x0A, &s);
}

void test_main(void) {
  const uint64_t a = tick();
  CHECK(a == 268);                                    // the first call: 0 plus one step
  uint64_t last = a;
  uint32_t steps_ok = 1;
  for (uint32_t i = 0; i < 1000; ++i) {               // strictly monotonic, one step each
    const uint64_t t = tick();
    steps_ok &= t == last + 268;
    last = t;
  }
  CHECK(steps_ok == 1);
  CHECK(last == 268u * 1001u);
  sleep_ns(1000000);                                  // its step, then 1 ms = 268112 ticks
  CHECK(tick() == last + 268u + 268112u + 268u);
  last += 268u + 268112u + 268u;
  sleep_ns(0);                                        // a yield: only its step
  CHECK(tick() == last + 268u + 268u);
  PASS("clock_call");
}
