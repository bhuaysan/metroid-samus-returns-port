// expect-stop: ControlMemory operation 0x00000006
#include "guest_test.h"
void test_main(void) {
  struct Regs a = {{6, 0x08000000u, 0, 0x1000, 3, 0}};
  svc_call(0x01, &a);
  PASS("s_memory_action");   // reaching this line is the failure
}
