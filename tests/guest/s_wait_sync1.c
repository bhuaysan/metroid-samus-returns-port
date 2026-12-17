// expect-stop: unimplemented svc 0x24 WaitSynchronization1
// svc 0x24 has no handler and must stop by name. This title does call it (docs/titles/msr.md,
// section 1), but its register interface is on no saved page (3dbrew "SVC",
// https://www.3dbrew.org/wiki/SVC gives the C signature only), so an answer would be a guess.
#include "guest_test.h"

void test_main(void) {
  struct Regs a = {{0xFFFF8000u, 0, 0, 0, 0, 0}};   // the current-thread alias, timeout 0
  svc_call(0x24, &a);
  PASS("s_wait_sync1");  // reaching this line is the failure
}
