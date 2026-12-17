// expect-stop: unimplemented svc 0x02 QueryMemory
// A service call that has no handler must stop the process; it must never return. 0x02
// QueryMemory has no handler in this import; this title calls it (docs/titles/msr.md, section 1),
// so it stops by name until its ticket adds the handler.
#include "guest_test.h"

void test_main(void) {
  struct Regs a = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x02, &a);
  PASS("s_unimplemented");  // reaching this line is the failure
}
