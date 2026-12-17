#include "guest_test.h"

// Every way a blocked wait can end gives back exactly the references it took, and the answer
// lands in the waiting thread's registers. A wait holds one reference per list entry and an
// arbiter wait one on its arbiter (runtime/hle/threads.cpp, finish_wait and
// threads_arbitrate_signal); one released too many frees an object while a handle still names
// it. The guest cannot read a reference count, so each end of a wait is followed by fresh
// objects of another kind (8 from the woken thread, 8 from main: a freed object's memory is
// handed out again, the reach of t_arbiter_close and t_wait_closed) and the old handle is used
// again: it must still name an object of its own kind in its own state.
//   1 signal, the same event twice in one list    4 an arbiter's SIGNAL
//   2 the timeout (r1 as passed)                   5 two threads wait on a thread that exits
//   3 64 events, the last one signalled            6 a second signal before the woken thread ran
#define TIMEOUT 0x09401BFEu
#define MARK 0x5A5A1234u
static uint64_t stack_hi[256], stack_t[256], stack_w2[256], stack_lo[256];
static uint32_t ev, ev2, arbiter, ev64[64], thread_t, ev_lo;
static volatile int32_t word;
static volatile uint32_t step, res0[8], res1[8], w2_res0, w2_res1;
static uint32_t list1[2], list2[1], list5[1];

static uint32_t new_event(void) {                      // CreateEvent, ONESHOT
  struct Regs e = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x17, &e);
  CHECK(e.r[0] == 0);
  return e.r[1];
}
static uint32_t new_arbiter(void) {                    // CreateAddressArbiter
  struct Regs a = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x21, &a);
  CHECK(a.r[0] == 0);
  return a.r[1];
}
static void bait_arbiters(void) {
  for (uint32_t i = 0; i < 8; ++i) new_arbiter();
}
static void bait_events(void) {
  for (uint32_t i = 0; i < 8; ++i) new_event();
}
static uint32_t call1(uint32_t number, uint32_t h) {
  struct Regs r = {{h, 0, 0, 0, 0, 0}};
  svc_call(number, &r);
  return r.r[0];
}
// Still an event: SignalEvent and ClearEvent take it (a freed one reused as an arbiter: 0xD8E007F7).
static void event_alive(uint32_t h) {
  CHECK(call1(0x18, h) == 0);
  CHECK(call1(0x19, h) == 0);
}
static struct Regs waitn(uint32_t* list, uint32_t n, uint32_t lo, uint32_t hi) {
  struct Regs w = {{lo, (uint32_t)list, n, 0, hi, 0}};
  svc_call(0x25, &w);
  return w;
}
static uint32_t arbitrate(uint32_t a, uint32_t type, int32_t value) {
  struct Regs r = {{a, (uint32_t)&word, type, (uint32_t)value, 0, 0}};
  svc_call(0x22, &r);
  return r.r[0];
}
static void sleep_ns(uint32_t ns) {
  struct Regs s = {{ns, 0, 0, 0, 0, 0}};
  svc_call(0x0A, &s);
}
static void exit_thread(void) {
  struct Regs x = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x09, &x);
  for (;;) {
  }
}
static uint32_t spawn(uint32_t priority, void (*fn)(uint32_t), uint64_t* stack_top) {
  struct Regs c = {{priority, (uint32_t)fn, 0, (uint32_t)stack_top, 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);
  CHECK(c.r[0] == 0);
  return c.r[1];
}

static void hi(uint32_t arg) {                         // priority 0x28: runs as soon as it is woken
  (void)arg;
  list1[0] = ev;
  list1[1] = ev;
  struct Regs w = waitn(list1, 2, 0xFFFFFFFFu, 0xFFFFFFFFu);   // 1
  res0[1] = w.r[0], res1[1] = w.r[1], step = 1;
  bait_arbiters();
  list2[0] = ev2;
  w = waitn(list2, 1, 1000000, 0);                    // 2: 1 ms, nobody signals
  res0[2] = w.r[0], res1[2] = w.r[1], step = 2;
  bait_arbiters();
  w = waitn(ev64, 64, 0xFFFFFFFFu, 0xFFFFFFFFu);      // 3
  res0[3] = w.r[0], res1[3] = w.r[1], step = 3;
  bait_arbiters();
  res0[4] = arbitrate(arbiter, 1, 1), step = 4;       // 4: 0 < 1, sleeps
  bait_events();
  list5[0] = thread_t;
  w = waitn(list5, 1, 0xFFFFFFFFu, 0xFFFFFFFFu);      // 5
  res0[5] = w.r[0], res1[5] = w.r[1], step = 5;
  bait_events();
  exit_thread();
}
static void t_exits(uint32_t arg) {                    // priority 0x31
  (void)arg;
  exit_thread();
}
static void w2(uint32_t arg) {                         // priority 0x2A: the second waiter of 5
  (void)arg;
  uint32_t list[1] = {thread_t};
  struct Regs w = waitn(list, 1, 0xFFFFFFFFu, 0xFFFFFFFFu);
  w2_res0 = w.r[0], w2_res1 = w.r[1];
  bait_events();
  exit_thread();
}
static void lo(uint32_t arg) {                         // priority 0x31
  (void)arg;
  uint32_t list[1] = {ev_lo};
  struct Regs w = waitn(list, 1, 0xFFFFFFFFu, 0xFFFFFFFFu);   // 6
  res0[6] = w.r[0], res1[6] = w.r[1];
  w = waitn(list, 1, 0, 0);                           // the second signal is still there
  res0[7] = w.r[0], res1[7] = w.r[1], step = 6;
  bait_events();
  exit_thread();
}

void test_main(void) {
  ev = new_event();
  ev2 = new_event();
  arbiter = new_arbiter();
  for (uint32_t i = 0; i < 64; ++i) ev64[i] = new_event();
  spawn(0x28, hi, stack_hi + 256);                    // runs at once and blocks in 1
  CHECK(step == 0);
  // 1: the waker's r1 is its own (MARK), the waiter's r0/r1 are the answer.
  struct Regs s = {{ev, MARK, 0, 0, 0, 0}};
  svc_call(0x18, &s);
  CHECK(s.r[0] == 0 && s.r[1] == MARK);
  CHECK(step == 1 && res0[1] == 0 && res1[1] == 0);
  bait_arbiters();
  event_alive(ev);
  // 2: hi's timeout ends inside main's sleep.
  sleep_ns(2000000);
  CHECK(step == 2 && res0[2] == TIMEOUT && res1[2] == (uint32_t)list2);
  bait_arbiters();
  event_alive(ev2);
  // 3
  s.r[0] = ev64[63], s.r[1] = MARK;
  svc_call(0x18, &s);
  CHECK(s.r[0] == 0 && s.r[1] == MARK);
  CHECK(step == 3 && res0[3] == 0 && res1[3] == 63);
  bait_arbiters();
  for (uint32_t i = 0; i < 64; ++i) event_alive(ev64[i]);
  // 4: thread_t is made first (lower than main: it waits), then the SIGNAL lets hi on to 5.
  thread_t = spawn(0x31, t_exits, stack_t + 256);
  word = 0;
  CHECK(arbitrate(arbiter, 0, 1) == 0);
  CHECK(step == 4 && res0[4] == 0);
  bait_events();
  CHECK(arbitrate(arbiter, 0, -1) == 0);              // still an arbiter
  // 5: w2 blocks on thread_t too; main's sleep lets thread_t run and exit.
  spawn(0x2A, w2, stack_w2 + 256);
  CHECK(step == 4);
  sleep_ns(1000000);
  CHECK(step == 5 && res0[5] == 0 && res1[5] == 0);
  CHECK(w2_res0 == 0 && w2_res1 == 0);
  bait_events();
  list5[0] = thread_t;
  struct Regs w = waitn(list5, 1, 0, 0);              // an exited thread stays signalled
  CHECK(w.r[0] == 0 && w.r[1] == 0);
  // 6: lo blocks during main's sleep; two signals before it runs: the second one stays.
  ev_lo = new_event();
  spawn(0x31, lo, stack_lo + 256);
  sleep_ns(1000000);
  CHECK(step == 5);
  CHECK(call1(0x18, ev_lo) == 0);
  CHECK(call1(0x18, ev_lo) == 0);
  sleep_ns(1000000);
  CHECK(step == 6 && res0[6] == 0 && res1[6] == 0 && res0[7] == 0 && res1[7] == 0);
  bait_arbiters();
  event_alive(ev_lo);
  PASS("wait_refs");
}
