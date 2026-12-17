#include "guest_test.h"

// Two threads hand a value back and forth through two events, and the scheduler's rules are
// checked on the way: a higher-priority thread made ready runs before the call that made it
// ready returns; a lower-priority one runs only while the main thread (priority 0x30) waits or
// sleeps.
struct Shared {
  volatile uint32_t value, started, tls, low_signalled, low_done;
  uint32_t ping, pong;
};
static struct Shared sh;
static uint64_t stack_high[256], stack_low[256];   // 2 KiB each; the top is 8-byte aligned

static uint32_t signal_event(uint32_t event) {        // svc 0x18 SignalEvent
  struct Regs s = {{event, 0, 0, 0, 0, 0}};
  svc_call(0x18, &s);
  return s.r[0];
}
static uint32_t wait_any(const uint32_t* handles, uint32_t count, uint32_t* index) {
  struct Regs w = {{0xFFFFFFFFu, (uint32_t)handles, count, 0, 0xFFFFFFFFu, 0}};
  svc_call(0x25, &w);                                 // WaitSynchronizationN, no timeout
  *index = w.r[1];
  return w.r[0];
}
static void exit_thread(void) {                       // svc 0x09 ExitThread
  struct Regs x = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x09, &x);
  for (;;) {
  }
}
static uint32_t create(uint32_t priority, void (*entry)(uint32_t), uint64_t* stack_top, uint32_t* handle) {
  struct Regs c = {{priority, (uint32_t)entry, (uint32_t)&sh, (uint32_t)stack_top, 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);                                 // CreateThread, processor -2
  *handle = c.r[1];
  return c.r[0];
}

static void high(uint32_t arg) {                      // priority 0x2F
  struct Shared* s = (struct Shared*)arg;             // r0 = CreateThread's argument
  s->tls = (uint32_t)t_tls();
  s->started = 1;
  for (;;) {
    uint32_t index;
    wait_any(&s->ping, 1, &index);
    if (s->value == 0) break;                         // 0: stop
    s->value = s->value + 1;
    signal_event(s->pong);
  }
  exit_thread();
}

static void low(uint32_t arg) {                       // priority 0x31
  struct Shared* s = (struct Shared*)arg;
  s->low_signalled = 1;
  signal_event(s->pong);                              // wakes main, which takes the lock at once
  s->low_done = 1;
  exit_thread();
}

void test_main(void) {
  struct Regs e = {{0, 0, 0, 0, 0, 0}};               // CreateEvent, reset type 0 = ONESHOT
  svc_call(0x17, &e);
  CHECK(e.r[0] == 0);
  sh.ping = e.r[1];
  struct Regs f = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x17, &f);
  CHECK(f.r[0] == 0);
  sh.pong = f.r[1];
  CHECK(sh.ping != 0 && sh.pong != 0 && sh.ping != sh.pong);

  uint32_t high_handle = 0;
  CHECK(create(0x2F, high, stack_high + 256, &high_handle) == 0);
  CHECK(high_handle != 0);
  CHECK(sh.started == 1);                             // it ran before CreateThread returned
  CHECK(sh.tls != (uint32_t)t_tls());                 // and has its own thread-local block
  CHECK(sh.tls - 0x1FF82000u < 0x1000u);

  uint32_t index;
  for (uint32_t v = 10; v < 13; ++v) {
    sh.value = v;
    CHECK(signal_event(sh.ping) == 0);
    CHECK(sh.value == v + 1);                         // it ran before SignalEvent returned
    index = 7;
    CHECK(wait_any(&sh.pong, 1, &index) == 0);        // its answer is waiting: no block
    CHECK(index == 0);
  }

  sh.value = 0;                                       // tell it to end
  CHECK(signal_event(sh.ping) == 0);
  uint32_t two[2] = {sh.pong, high_handle};
  index = 7;
  CHECK(wait_any(two, 2, &index) == 0);               // a thread that ended is signalled
  CHECK(index == 1);

  uint32_t low_handle = 0;
  CHECK(create(0x31, low, stack_low + 256, &low_handle) == 0);
  CHECK(sh.low_signalled == 0);                       // lower priority: it has not run yet
  index = 7;
  CHECK(wait_any(&sh.pong, 1, &index) == 0);          // main blocks; low runs and signals
  CHECK(index == 0);
  CHECK(sh.low_signalled == 1);
  CHECK(sh.low_done == 0);                            // main took the lock back at once
  struct Regs z = {{1000000, 0, 0, 0, 0, 0}};         // SleepThread 1 ms: low runs to its end
  svc_call(0x0A, &z);
  CHECK(sh.low_done == 1);
  index = 7;
  CHECK(wait_any(&low_handle, 1, &index) == 0);
  CHECK(index == 0);

  CHECK(signal_event(high_handle) & 0x80000000u);     // a thread is not an event
  uint32_t bogus = 0x12345678u;
  CHECK(wait_any(&bogus, 1, &index) & 0x80000000u);   // a number is not a handle
  uint32_t unused;
  CHECK(create(0x40, low, stack_low + 256, &unused) == 0xE0E01BFDu);   // priority above 0x3F
  PASS("threads");
}
