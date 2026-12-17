#include "guest_test.h"

// An object a thread waits on stays alive when its last handle is closed. Main waits on event E
// and on a thread handle; the lower-priority thread closes E, creates event F (which reuses E's
// memory if E was freed) and signals F. Main must not wake for that; it wakes only when the
// thread ends (index 1).
struct Shared {
  uint32_t e;
};
static struct Shared sh;
static uint64_t stack_low[256];

static void low(uint32_t arg) {                       // priority 0x31
  struct Shared* s = (struct Shared*)arg;
  struct Regs c = {{s->e, 0, 0, 0, 0, 0}};
  svc_call(0x23, &c);                                 // CloseHandle(E): its only handle
  struct Regs f = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x17, &f);                                 // CreateEvent F
  struct Regs g = {{f.r[1], 0, 0, 0, 0, 0}};
  svc_call(0x18, &g);                                 // SignalEvent F
  struct Regs x = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x09, &x);                                 // ExitThread
  for (;;) {
  }
}

void test_main(void) {
  struct Regs e = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x17, &e);
  CHECK(e.r[0] == 0);
  sh.e = e.r[1];
  struct Regs c = {{0x31, (uint32_t)low, (uint32_t)&sh, (uint32_t)(stack_low + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);
  CHECK(c.r[0] == 0);
  uint32_t handles[2] = {sh.e, c.r[1]};
  struct Regs w = {{0xFFFFFFFFu, (uint32_t)handles, 2, 0, 0xFFFFFFFFu, 0}};
  svc_call(0x25, &w);                                 // WaitSynchronizationN, no timeout
  CHECK(w.r[0] == 0);
  CHECK(w.r[1] == 1);                                 // the thread ended; E was never signalled
  PASS("wait_closed");
}
