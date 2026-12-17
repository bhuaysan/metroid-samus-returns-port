// expect-stop: RestoreVramSysArea without the rendering rights
#include "gsp_test.h"
void test_main(void) {   // As SaveVramSysArea, only with the rights
  const uint32_t gsp = gsp_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x001A0000u;
  struct Regs r = {{gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  PASS("s_gsp_restore_noright");   // reaching this line is the failure
}
