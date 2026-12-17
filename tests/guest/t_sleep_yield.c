#include "guest_test.h"

// ASSUMPTION: SleepThread with 0 hands the lock to a ready thread of the same priority and not
// to one of lower priority (runtime/hle/svc_sleep_thread); flips if a saved page gives another
// meaning to a non-positive sleep. Main has 0x30.
static uint64_t stack_same[256], stack_low[256];
static volatile uint32_t same_ran, low_ran;

static void mark_and_exit(volatile uint32_t* flag) {
  *flag = 1;
  struct Regs x = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x09, &x);                                 // ExitThread
  for (;;) {
  }
}
static void same(uint32_t arg) { (void)arg; mark_and_exit(&same_ran); }
static void low(uint32_t arg) { (void)arg; mark_and_exit(&low_ran); }

void test_main(void) {
  struct Regs l = {{0x31, (uint32_t)low, 0, (uint32_t)(stack_low + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &l);                                 // CreateThread, lower priority
  CHECK(l.r[0] == 0);
  struct Regs c = {{0x30, (uint32_t)same, 0, (uint32_t)(stack_same + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);                                 // CreateThread, the same priority
  CHECK(c.r[0] == 0);
  CHECK(same_ran == 0 && low_ran == 0);               // neither preempts main
  struct Regs z = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x0A, &z);                                 // SleepThread(0): yield
  CHECK(same_ran == 1);
  CHECK(low_ran == 0);
  uint32_t h = l.r[1];
  struct Regs w = {{0xFFFFFFFFu, (uint32_t)&h, 1, 0, 0xFFFFFFFFu, 0}};
  svc_call(0x25, &w);                                 // main blocks: low runs to its end
  CHECK(w.r[0] == 0 && low_ran == 1);
  PASS("sleep_yield");
}
