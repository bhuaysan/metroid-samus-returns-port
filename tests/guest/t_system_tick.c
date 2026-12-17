#include "guest_test.h"

// GetSystemTick returns the CPU ticks since power-on in r0 (low) and r1 (high), at 268,111,856
// per second (3dbrew "Hardware", https://www.3dbrew.org/wiki/Hardware). Here: the count never
// goes back, and across a 10 ms SleepThread it grows by at least 10 ms worth of ticks.
static uint64_t tick(void) {                           // svc 0x28 GetSystemTick
  struct Regs t = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x28, &t);
  return ((uint64_t)t.r[1] << 32) | t.r[0];
}

void test_main(void) {
  const uint64_t a = tick();
  const uint64_t b = tick();
  CHECK(b >= a);
  struct Regs s = {{10000000u, 0, 0, 0, 0, 0}};       // SleepThread 10 ms
  svc_call(0x0A, &s);
  const uint64_t c = tick();
  CHECK(c - b >= 2681118u);                           // 10 ms at 268,111,856 Hz, rounded down
  CHECK(c - b < 268111856u * 20ull);                  // and not more than the 20 s a run may take
  PASS("system_tick");
}
