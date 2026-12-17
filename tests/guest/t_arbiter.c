#include "guest_test.h"

// ArbitrateAddress WAIT_IF_LESS_THAN (1), DECREMENT_AND_WAIT_IF_LESS_THAN (2), and SIGNAL (0)
// with its count. The waiters have priority 0x28 and 0x20, higher than main's 0x30: each runs
// as soon as it is ready, so main goes on only once it has slept or ended.
struct Waiter {
  uint32_t type;
  int32_t value;
  volatile uint32_t started, woke, result;
};
static uint32_t arbiter, other;                       // two address arbiters
static volatile int32_t word, word2;
static struct Waiter low, high;
static uint64_t stack_low[256], stack_high[256];      // 2 KiB each; the top is 8-byte aligned

static uint32_t arbitrate(uint32_t h, volatile int32_t* addr, uint32_t type, int32_t value) {
  struct Regs a = {{h, (uint32_t)addr, type, (uint32_t)value, 0, 0}};
  svc_call(0x22, &a);                                 // ArbitrateAddress
  return a.r[0];
}
static void waiter(uint32_t arg) {
  struct Waiter* w = (struct Waiter*)arg;
  w->started = 1;
  w->result = arbitrate(arbiter, &word, w->type, w->value);
  w->woke = 1;
  struct Regs x = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x09, &x);                                 // ExitThread
  for (;;) {
  }
}
static void start(struct Waiter* w, uint32_t priority, uint64_t* top, uint32_t type, int32_t value) {
  w->type = type;
  w->value = value;
  w->result = 7;
  struct Regs c = {{priority, (uint32_t)waiter, (uint32_t)w, (uint32_t)top, 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);                                 // CreateThread: it runs at once
  CHECK(c.r[0] == 0);
  CHECK(w->started == 1);
}

void test_main(void) {
  struct Regs a = {{0, 0, 0, 0, 0, 0}}, b = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x21, &a);                                 // CreateAddressArbiter, twice
  svc_call(0x21, &b);
  arbiter = a.r[1];
  other = b.r[1];

  word = 1;
  CHECK(arbitrate(arbiter, &word, 1, 1) == 0);        // 1 is not less than 1: no sleep
  word = 5;
  CHECK(arbitrate(arbiter, &word, 2, 1) == 0);        // decremented first; 4 is not less than 1
  CHECK(word == 4);

  word = 0;
  start(&low, 0x28, stack_low + 256, 2, 0);           // decrements to -1; -1 < 0: sleeps
  CHECK(word == -1);
  start(&high, 0x20, stack_high + 256, 1, 1);         // -1 < 1: sleeps
  CHECK(low.woke == 0 && high.woke == 0);
  CHECK(arbitrate(other, &word, 0, -1) == 0);         // another arbiter: wakes nobody
  CHECK(arbitrate(arbiter, &word2, 0, -1) == 0);      // another address: wakes nobody
  CHECK(low.woke == 0 && high.woke == 0);
  CHECK(arbitrate(arbiter, &word, 0, 1) == 0);        // one: the highest priority, not the first
  CHECK(high.woke == 1 && high.result == 0);
  CHECK(low.woke == 0);
  CHECK(arbitrate(arbiter, &word, 0, -1) == 0);       // negative: all that are left
  CHECK(low.woke == 1 && low.result == 0);
  PASS("arbiter");
}
