#include "guest_test.h"

// ClearEvent answers a handle that is not an event, and ArbitrateAddress a handle that is not
// an address arbiter, with "invalid handle" (0xD8E007F7), as for a handle that does not exist
// (t_apt_initialize.c). The wrong-kind handles are real and open: an arbiter, an event, and the
// APT lock (a mutex). Without the kind test the calls would succeed on them.
static uint32_t word;   // a valid guest address for ArbitrateAddress

static uint32_t send(uint32_t session) {              // svc 0x32 SendSyncRequest
  struct Regs r = {{session, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  return r.r[0];
}
static uint32_t clear_event(uint32_t h) {
  struct Regs a = {{h, 0, 0, 0, 0, 0}};
  svc_call(0x19, &a);
  return a.r[0];
}
static uint32_t arbitrate(uint32_t h) {               // SIGNAL, all waiters
  struct Regs a = {{h, (uint32_t)&word, 0, 0xFFFFFFFFu, 0, 0}};
  svc_call(0x22, &a);
  return a.r[0];
}

void test_main(void) {
  struct Regs ar = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x21, &ar);                                // CreateAddressArbiter
  CHECK(ar.r[0] == 0);
  struct Regs ev = {{0, 1, 0, 0, 0, 0}};
  svc_call(0x17, &ev);                                // CreateEvent, STICKY
  CHECK(ev.r[0] == 0);

  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);
  CHECK(c.r[0] == 0);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00050100u; cmd[1] = 0x3A545041u; cmd[2] = 0x00000041u; cmd[3] = 5; cmd[4] = 0;
  CHECK(send(c.r[1]) == 0);
  const uint32_t apt = cmd[3];
  cmd[0] = 0x00010040u; cmd[1] = 0;                   // GetLockHandle
  CHECK(send(apt) == 0);
  const uint32_t lock = cmd[5];
  CHECK(lock != 0);

  CHECK(clear_event(ar.r[1]) == 0xD8E007F7u);         // arbiter is not an event
  CHECK(clear_event(lock) == 0xD8E007F7u);            // mutex is not an event
  CHECK(arbitrate(ev.r[1]) == 0xD8E007F7u);           // event is not an arbiter
  CHECK(arbitrate(lock) == 0xD8E007F7u);              // mutex is not an arbiter
  CHECK(clear_event(ev.r[1]) == 0);                   // the right kinds still work
  CHECK(arbitrate(ar.r[1]) == 0);
  PASS("kind_checks");
}
