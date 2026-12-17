#include "guest_test.h"

// 0xFFFF8000 names the calling thread in a wait list (3dbrew "SVC",
// https://www.3dbrew.org/wiki/SVC, special-purpose handles: "Handle to the active thread"). The
// thread has not ended, so the wait returns for the other handle, a signalled STICKY event.
void test_main(void) {
  struct Regs e = {{0, 1, 0, 0, 0, 0}};
  svc_call(0x17, &e);                                 // CreateEvent STICKY
  CHECK(e.r[0] == 0);
  struct Regs s = {{e.r[1], 0, 0, 0, 0, 0}};
  svc_call(0x18, &s);                                 // SignalEvent
  CHECK(s.r[0] == 0);
  uint32_t handles[2] = {0xFFFF8000u, e.r[1]};
  struct Regs w = {{0xFFFFFFFFu, (uint32_t)handles, 2, 0, 0xFFFFFFFFu, 0}};
  svc_call(0x25, &w);                                 // WaitSynchronizationN, no timeout
  CHECK(w.r[0] == 0);
  CHECK(w.r[1] == 1);
  PASS("wait_self");
}
