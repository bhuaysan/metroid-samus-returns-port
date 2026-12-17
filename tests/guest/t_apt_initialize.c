#include "guest_test.h"

// APT:A Initialize returns two events, the notification event (clear at start) and the resume
// event (signalled at start). This is what the game does next: a thread waits on both, the
// resume event wakes it, it clears that event with ClearEvent and signals an address with
// ArbitrateAddress. Here a second thread waits on both after the clear and blocks, and
// SignalEvent on the resume event wakes it.
struct Shared {
  volatile uint32_t started, woke;
  uint32_t list[2];
};
static struct Shared sh;
static uint64_t stack_high[256];   // 2 KiB; the top is 8-byte aligned
static uint32_t word;              // the address ArbitrateAddress signals

static uint32_t send(uint32_t session) {              // svc 0x32 SendSyncRequest
  struct Regs r = {{session, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  return r.r[0];
}
static uint32_t wait_one(uint32_t handle) {           // WaitSynchronizationN, no timeout
  struct Regs w = {{0xFFFFFFFFu, (uint32_t)&handle, 1, 0, 0xFFFFFFFFu, 0}};
  svc_call(0x25, &w);
  return w.r[0];
}
static uint32_t one_arg(uint32_t svc, uint32_t r0) {  // a call that takes r0 and returns r0
  struct Regs a = {{r0, 0, 0, 0, 0, 0}};
  svc_call(svc, &a);
  return a.r[0];
}

static void high(uint32_t arg) {                      // priority 0x18
  struct Shared* s = (struct Shared*)arg;
  s->started = 1;
  struct Regs w = {{0xFFFFFFFFu, (uint32_t)s->list, 2, 0, 0xFFFFFFFFu, 0}};
  svc_call(0x25, &w);                                 // blocks: both events are clear
  s->woke = 1 + w.r[1];                               // 2: the resume event woke it
  struct Regs x = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x09, &x);                                 // ExitThread
}

void test_main(void) {
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);                                 // ConnectToPort
  CHECK(c.r[0] == 0);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00050100u;                               // GetServiceHandle("APT:A")
  cmd[1] = 0x3A545041u;
  cmd[2] = 0x00000041u;
  cmd[3] = 5;
  cmd[4] = 0;
  CHECK(send(c.r[1]) == 0);
  const uint32_t apt = cmd[3];

  cmd[0] = 0x00020080u;                               // Initialize
  cmd[1] = 0x300;                                     // AppID: Application
  cmd[2] = 0;                                         // AppletAttr: POS_APP
  CHECK(send(apt) == 0);
  CHECK(cmd[0] == 0x00020043u);                       // 1 normal word, 3 translate words
  CHECK(cmd[1] == 0);                                 // result
  CHECK(cmd[2] == 0x04000000u);                       // descriptor: two handles, copied
  const uint32_t notification = cmd[3], resume = cmd[4];
  CHECK(notification != 0 && resume != 0 && notification != resume && resume != apt);

  CHECK(wait_one(resume) == 0);                       // signalled at start: returns at once
  CHECK(wait_one(resume) == 0);                       // STICKY: the wait did not reset it
  CHECK(one_arg(0x19, resume) == 0);                  // ClearEvent
  CHECK(one_arg(0x19, 0x7FFFFFFFu) == 0xD8E007F7u);   // ClearEvent, no such handle

  sh.list[0] = notification;
  sh.list[1] = resume;
  struct Regs t = {{0x18, (uint32_t)high, (uint32_t)&sh, (uint32_t)(stack_high + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &t);                                 // CreateThread, processor -2
  CHECK(t.r[0] == 0);
  CHECK(sh.started == 1);                             // it ran before CreateThread returned
  CHECK(sh.woke == 0);                                // and waits: ClearEvent reset the event
  CHECK(one_arg(0x18, resume) == 0);                  // SignalEvent: it wakes, runs and exits
  CHECK(sh.woke == 2);

  struct Regs a = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x21, &a);                                 // CreateAddressArbiter
  CHECK(a.r[0] == 0);
  struct Regs s = {{a.r[1], (uint32_t)&word, 0, 0xFFFFFFFFu, 0, 0}};
  svc_call(0x22, &s);                                 // ArbitrateAddress SIGNAL, all waiters
  CHECK(s.r[0] == 0);
  struct Regs b = {{0x7FFFFFFFu, (uint32_t)&word, 0, 0xFFFFFFFFu, 0, 0}};
  svc_call(0x22, &b);                                 // ArbitrateAddress, no such handle
  CHECK(b.r[0] == 0xD8E007F7u);
  PASS("apt_initialize");
}
