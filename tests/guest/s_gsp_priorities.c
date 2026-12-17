// expect-stop: SetInternalPriorities 0x10 0x11
#include "gsp_test.h"
// 0x10 and 0x11 are both below the 0x40 limit on 3dbrew "GSPGPU:SetInternalPriorities"
// (https://www.3dbrew.org/wiki/GSPGPU:SetInternalPriorities), but this port answers only 0x19
// and 0x1A.
void test_main(void) {
  const uint32_t gsp = gsp_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x001E0080u; cmd[1] = 0x10; cmd[2] = 0x11;
  struct Regs r = {{gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  PASS("s_gsp_priorities");      // reaching this line is the failure
}
