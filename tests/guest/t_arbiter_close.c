#include "guest_test.h"

// A thread that waits keeps its arbiter alive. Main closes the arbiter's only handle while the
// waiter sleeps on it, then makes another arbiter (which gets the freed object's memory if the
// first was freed) and signals that one on the same address. The waiter belongs to the first
// arbiter and must not wake.
static uint32_t arbiter;
static volatile int32_t word;
static volatile uint32_t started, woke;
static uint64_t stack_w[256];

static void waiter(uint32_t arg) {
  (void)arg;
  started = 1;
  struct Regs a = {{arbiter, (uint32_t)&word, 1, 1, 0, 0}};
  svc_call(0x22, &a);                                 // 0 < 1: sleeps
  woke = 1;
  struct Regs x = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x09, &x);                                 // ExitThread
  for (;;) {
  }
}

void test_main(void) {
  struct Regs a = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x21, &a);                                 // CreateAddressArbiter
  arbiter = a.r[1];
  struct Regs c = {{0x28, (uint32_t)waiter, 0, (uint32_t)(stack_w + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);                                 // runs at once, higher than main
  CHECK(c.r[0] == 0 && started == 1 && woke == 0);
  struct Regs x = {{arbiter, 0, 0, 0, 0, 0}};
  svc_call(0x23, &x);                                 // CloseHandle: its only handle
  CHECK(x.r[0] == 0);
  struct Regs b = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x21, &b);                                 // a new arbiter, maybe at the same address
  CHECK(b.r[0] == 0);
  struct Regs s = {{b.r[1], (uint32_t)&word, 0, 0xFFFFFFFFu, 0, 0}};
  svc_call(0x22, &s);                                 // SIGNAL all, on the new arbiter
  CHECK(s.r[0] == 0);
  CHECK(woke == 0);                                   // the sleeper is not this arbiter's
  PASS("arbiter_close");
}
