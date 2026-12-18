// expect-stop: SetInternalPriorities 0x10 0x1a
#include "gsp_test.h"
void test_main(void) {   // the second value is 0x1A; only the first is wrong
  const uint32_t gsp = gsp_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x001E0080u; cmd[1] = 0x10; cmd[2] = 0x1A;
  struct Regs r = {{gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  PASS("s_gsp_priorities_first");   // reaching this line is the failure
}
