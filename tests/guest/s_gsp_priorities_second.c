// expect-stop: SetInternalPriorities 0x19 0x11
#include "gsp_test.h"
void test_main(void) {   // the first value is 0x19; only the second is wrong
  const uint32_t gsp = gsp_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x001E0080u; cmd[1] = 0x19; cmd[2] = 0x11;
  struct Regs r = {{gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  PASS("s_gsp_priorities_second");   // reaching this line is the failure
}
