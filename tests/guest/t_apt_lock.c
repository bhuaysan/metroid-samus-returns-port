#include "guest_test.h"

// APT:A GetLockHandle hands out the APT lock, a mutex that starts free. This is what the game
// does: it asks for the lock, closes the APT:A session, and waits on the lock. Two GetLockHandle
// calls name the same mutex, so a second thread waiting on it blocks.
struct Shared {
  volatile uint32_t started, woke;
  uint32_t lock, never;
};
static struct Shared sh;
static uint64_t stack_high[256];   // 2 KiB; the top is 8-byte aligned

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
static uint32_t get_lock(uint32_t apt) {              // GetLockHandle, flags 0
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00010040u;
  cmd[1] = 0;
  CHECK(send(apt) == 0);
  CHECK(cmd[0] == 0x000100C2u);                       // 3 normal words, 2 translate words
  CHECK(cmd[1] == 0);                                 // result
  CHECK(cmd[2] == 0);                                 // AppletAttr
  CHECK(cmd[3] == 0);                                 // APT state
  CHECK(cmd[4] == 0);                                 // descriptor: one handle, copied
  return cmd[5];
}

static void high(uint32_t arg) {                      // priority 0x18
  struct Shared* s = (struct Shared*)arg;
  s->started = 1;
  wait_one(s->lock);                                  // blocks: main holds the lock
  s->woke = 1;
  wait_one(s->never);                                 // (only after a wrong wake) let main report it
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

  const uint32_t first = get_lock(apt);
  CHECK(first != 0 && first != apt);
  const uint32_t second = get_lock(apt);
  CHECK(second != 0 && second != first);
  struct Regs x = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x23, &x);                                 // CloseHandle: the game closes APT:A
  CHECK(x.r[0] == 0);

  CHECK(wait_one(first) == 0);                        // free at start: main takes it at once

  struct Regs e = {{0, 0, 0, 0, 0, 0}};               // CreateEvent, ONESHOT: nobody signals it
  svc_call(0x17, &e);
  CHECK(e.r[0] == 0);
  sh.never = e.r[1];
  sh.lock = second;
  struct Regs t = {{0x18, (uint32_t)high, (uint32_t)&sh, (uint32_t)(stack_high + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &t);                                 // CreateThread, processor -2
  CHECK(t.r[0] == 0);
  CHECK(sh.started == 1);                             // it ran before CreateThread returned
  CHECK(sh.woke == 0);                                // and waits: the second handle names the held lock
  PASS("apt_lock");
}
