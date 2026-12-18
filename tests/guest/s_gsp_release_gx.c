// expect-stop: SaveVramSysArea without the rendering rights
#include "gsp_test.h"
void test_main(void) {   // After ReleaseRight the rights are gone
  const uint32_t gsp = gsp_session();
  gsp_acquire(gsp, 0, 0, 0xFFFF8001u);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00170000u;                               // ReleaseRight
  struct Regs r = {{gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  cmd[0] = 0x00190000u;                               // SaveVramSysArea: needs them
  struct Regs q = {{gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);
  PASS("s_gsp_release_gx");   // reaching this line is the failure
}
