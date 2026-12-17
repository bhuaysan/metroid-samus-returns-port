// expect-stop: DuplicateHandle of the current process
#include "guest_test.h"
void test_main(void) {
  struct Regs r = {{0, 0xFFFF8001u, 0, 0, 0, 0}};
  svc_call(0x27, &r);
  PASS("s_duplicate_process");   // reaching this line is the failure
}
