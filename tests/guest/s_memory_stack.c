// expect-stop: ControlMemory overlaps mapped memory at 0x0fff0000
#include "guest_test.h"
void test_main(void) {
  struct Regs a = {{3, 0x0FFF0000u, 0, 0x10000, 3, 0}};
  svc_call(0x01, &a);
  PASS("s_memory_stack");    // reaching this line is the failure
}
