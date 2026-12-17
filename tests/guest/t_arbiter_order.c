#include "guest_test.h"

// Two waiters of the same priority on one arbiter and address; SIGNAL with count 1 wakes the one
// that began to wait first (first come, first served within a priority).
static uint32_t arbiter;
static volatile int32_t word;
static volatile uint32_t woke[2];
static uint64_t stack_w[2][256];

static void waiter(uint32_t arg) {
  struct Regs a = {{arbiter, (uint32_t)&word, 1, 1, 0, 0}};
  svc_call(0x22, &a);                                 // 0 < 1: sleeps
  woke[arg] = 1;
  struct Regs x = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x09, &x);                                 // ExitThread
  for (;;) {
  }
}

void test_main(void) {
  struct Regs a = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x21, &a);
  arbiter = a.r[1];
  for (uint32_t i = 0; i < 2; ++i) {
    struct Regs c = {{0x28, (uint32_t)waiter, i, (uint32_t)(stack_w[i] + 256), 0xFFFFFFFEu, 0}};
    svc_call(0x08, &c);                               // runs at once and sleeps
    CHECK(c.r[0] == 0 && woke[i] == 0);
  }
  struct Regs s = {{arbiter, (uint32_t)&word, 0, 1, 0, 0}};
  svc_call(0x22, &s);                                 // SIGNAL one
  CHECK(s.r[0] == 0);
  CHECK(woke[0] == 1 && woke[1] == 0);                // the first to wait wakes
  struct Regs t = {{arbiter, (uint32_t)&word, 0, 0xFFFFFFFFu, 0, 0}};
  svc_call(0x22, &t);                                 // the rest
  CHECK(woke[1] == 1);
  PASS("arbiter_order");
}
