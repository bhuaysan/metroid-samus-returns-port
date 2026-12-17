// expect-stop: WaitSynchronizationN with a timeout of -2 ns
#include "guest_test.h"
// -1 waits for ever, 0 and above time out on the virtual clock; no saved page gives another
// negative timeout a meaning, so it stops.
void test_main(void) {
  struct Regs e = {{0, 1, 0, 0, 0, 0}};
  svc_call(0x17, &e);                                 // a STICKY event
  uint32_t h = e.r[1];
  struct Regs w = {{0xFFFFFFFEu, (uint32_t)&h, 1, 0, 0xFFFFFFFFu, 0}};   // -2 ns
  svc_call(0x25, &w);
  PASS("s_wait_timeout");       // reaching this line is the failure
}
