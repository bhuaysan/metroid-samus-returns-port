#include "guest_test.h"

// Every service call moves the virtual clock on by one step (runtime/hle/threads.cpp,
// kTicksPerCall), not only GetSystemTick, so a thread that yields in a loop while a higher one
// sleeps lets the sleeper's time come. On a console the sleeper wakes after its time and
// preempts.
// Main (0x30) creates spin (0x31): 1 step, 268. It sleeps 1 ms: its own step, 536, and the
// wake time 536 + 268112 = 268648. Spin's yields add 268 each; the 1001st reaches 268804 >=
// 268648 (the 1000th, 268536, is short), main wakes and the yield hands it the lock before
// spin counts that yield. Without the step per call the clock never moves and this hangs.
static uint64_t stack_spin[256];
static volatile uint32_t done, spins;

static void spin(uint32_t arg) {
  (void)arg;
  while (!done) {
    struct Regs s = {{0, 0, 0, 0, 0, 0}};
    svc_call(0x0A, &s);                               // SleepThread(0): a yield
    spins = spins + 1;
  }
  for (;;) {
    struct Regs s = {{1000000000u, 0, 0, 0, 0, 0}};
    svc_call(0x0A, &s);                               // out of the way until the end
  }
}

void test_main(void) {
  struct Regs c = {{0x31, (uint32_t)spin, 0, (uint32_t)(stack_spin + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);                                 // CreateThread, lower priority: ready
  CHECK(c.r[0] == 0 && spins == 0);
  struct Regs s = {{1000000, 0, 0, 0, 0, 0}};
  svc_call(0x0A, &s);                                 // SleepThread 1 ms: spin yields meanwhile
  CHECK(spins == 1000);                               // main woke inside spin's 1001st yield
  struct Regs t = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x28, &t);                                 // GetSystemTick: 268804 + its own step
  CHECK(t.r[1] == 0 && t.r[0] == 268804u + 268u);
  done = 1;
  PASS("clock_yield_spin");
}
