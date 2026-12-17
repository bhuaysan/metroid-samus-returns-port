#include "guest_test.h"

// The semaphore that srv: EnableNotification hands out can be waited on, and it is never
// signalled because nothing publishes a notification. Its waiter blocks while the creator runs on.
struct Shared {
  volatile uint32_t started, woke;
  uint32_t notify, event;
};
static struct Shared sh;
static uint64_t stack_high[256], stack_low[256];   // 2 KiB each; the top is 8-byte aligned

static uint32_t send(uint32_t session) {              // svc 0x32 SendSyncRequest
  struct Regs r = {{session, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  return r.r[0];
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
static uint32_t create(uint32_t priority, void (*entry)(uint32_t), uint64_t* stack_top) {
  struct Regs c = {{priority, (uint32_t)entry, (uint32_t)&sh, (uint32_t)stack_top, 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);                                 // CreateThread, processor -2
  return c.r[0];
}

static void high(uint32_t arg) {                      // priority 0x18
  struct Shared* s = (struct Shared*)arg;
  s->started = 1;
  uint32_t index;
  wait_any(&s->notify, 1, &index);                    // blocks: nobody releases the semaphore
  s->woke = 1;
  exit_thread();
}

static void low(uint32_t arg) {                       // priority 0x31
  struct Shared* s = (struct Shared*)arg;
  struct Regs g = {{s->event, 0, 0, 0, 0, 0}};
  svc_call(0x18, &g);                                 // SignalEvent: wakes main
  exit_thread();
}

void test_main(void) {
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);                                 // ConnectToPort
  CHECK(c.r[0] == 0);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00020000u;                               // EnableNotification
  CHECK(send(c.r[1]) == 0);
  CHECK(cmd[0] == 0x00020042u);
  CHECK(cmd[1] == 0);
  sh.notify = cmd[3];
  CHECK(sh.notify != 0);

  struct Regs e = {{0, 0, 0, 0, 0, 0}};               // CreateEvent, reset type 0 = ONESHOT
  svc_call(0x17, &e);
  CHECK(e.r[0] == 0);
  sh.event = e.r[1];

  CHECK(create(0x18, high, stack_high + 256) == 0);
  CHECK(sh.started == 1);                             // it ran before CreateThread returned
  CHECK(sh.woke == 0);                                // and now waits; main runs on

  CHECK(create(0x31, low, stack_low + 256) == 0);
  uint32_t two[2] = {sh.notify, sh.event};
  uint32_t index = 7;
  CHECK(wait_any(two, 2, &index) == 0);               // main blocks; low runs and signals
  CHECK(index == 1);                                  // the event woke it, not the semaphore
  CHECK(sh.woke == 0);                                // the first waiter still waits
  PASS("semaphore");
}
