// expect-stop: unimplemented svc 0x04 GetProcessAffinityMask
// A service call that has no handler must stop the process; it must never return. 0x04
// GetProcessAffinityMask is still a TODO entry in runtime/hle/svc_list.inc, so it stops by
// name until its ticket adds the handler.
#include "guest_test.h"

void test_main(void) {
  struct Regs a = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x04, &a);
  PASS("s_unimplemented");  // reaching this line is the failure
}
