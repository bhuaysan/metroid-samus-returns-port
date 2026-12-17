#include "guest_test.h"

// The owner of a mutex may lock it again, and must unlock it as often as it locked it. This is
// what the game does with the APT lock: it takes the lock, and a function it calls takes it
// again, unlocks it, and returns; then the outer level unlocks it. A second thread waiting on the
// lock wakes only after the last unlock.
struct Shared {
  volatile uint32_t started, woke, released;
  uint32_t lock;
};
static struct Shared sh;
static uint64_t stack_high[256];   // 2 KiB; the top is 8-byte aligned

static uint32_t wait_one(uint32_t handle) {           // WaitSynchronizationN, no timeout
  struct Regs w = {{0xFFFFFFFFu, (uint32_t)&handle, 1, 0, 0xFFFFFFFFu, 0}};
  svc_call(0x25, &w);
  return w.r[0];
}
static uint32_t release(uint32_t handle) {            // svc 0x14 ReleaseMutex
  struct Regs r = {{handle, 0, 0, 0, 0, 0}};
  svc_call(0x14, &r);
  return r.r[0];
}

static void high(uint32_t arg) {                      // priority 0x18
  struct Shared* s = (struct Shared*)arg;
  s->started = 1;
  wait_one(s->lock);                                  // blocks: main holds the lock
  s->woke = 1;
  s->released = 1 + release(s->lock);                 // 1: it owned the lock, and freed it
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
  struct Regs r = {{c.r[1], 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  CHECK(r.r[0] == 0);
  const uint32_t apt = cmd[3];
  cmd[0] = 0x00010040u;                               // GetLockHandle: the APT lock, a mutex
  cmd[1] = 0;
  struct Regs q = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);
  CHECK(q.r[0] == 0);
  sh.lock = cmd[5];

  CHECK(wait_one(sh.lock) == 0);                      // free: main locks it (count 1)
  CHECK(wait_one(sh.lock) == 0);                      // the owner again: returns (count 2)
  struct Regs t = {{0x18, (uint32_t)high, (uint32_t)&sh, (uint32_t)(stack_high + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &t);                                 // CreateThread, processor -2
  CHECK(t.r[0] == 0);
  CHECK(sh.started == 1);                             // it ran before CreateThread returned
  CHECK(sh.woke == 0);                                // and waits: main holds the lock
  CHECK(release(sh.lock) == 0);                       // count 1: still held
  CHECK(sh.woke == 0);
  CHECK(release(sh.lock) == 0);                       // count 0: free, the waiter takes it
  CHECK(sh.woke == 1);                                // it ran at once: higher priority
  CHECK(sh.released == 1);
  CHECK(wait_one(sh.lock) == 0);                      // free again: main locks it
  CHECK(release(sh.lock) == 0);

  CHECK(release(0x7FFFFFFFu) == 0xD8E007F7u);         // no such handle
  CHECK(release(apt) == 0xD8E007F7u);                 // a session, not a mutex
  PASS("mutex_recursive");
}
