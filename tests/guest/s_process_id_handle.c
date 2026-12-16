// expect-stop: GetProcessId for process handle 0x00012345
#include "guest_test.h"
void test_main(void) {   // another process's handle: only the current process is accepted
  struct Regs a = {{0, 0x00012345u, 0, 0, 0, 0}};
  svc_call(0x35, &a);
  PASS("s_process_id_handle");   // reaching this line is the failure
}
