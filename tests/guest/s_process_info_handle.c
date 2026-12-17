// expect-stop: GetProcessInfo handle 0x00000000
#include "guest_test.h"
void test_main(void) {   // another handle: only the current process alias is accepted
  struct Regs a = {{0, 0x00000000u, 0x14u, 0, 0, 0}};
  svc_call(0x2B, &a);
  PASS("s_process_info_handle");   // reaching this line is the failure
}
