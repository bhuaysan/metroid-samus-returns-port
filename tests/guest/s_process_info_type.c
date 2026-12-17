// expect-stop: GetProcessInfo type 0
#include "guest_test.h"
void test_main(void) {   // ProcessInfoType 0 is listed on the saved SVC page but not implemented
  struct Regs a = {{0, 0xFFFF8001u, 0x00000000u, 0, 0, 0}};
  svc_call(0x2B, &a);
  PASS("s_process_info_type");   // reaching this line is the failure
}
