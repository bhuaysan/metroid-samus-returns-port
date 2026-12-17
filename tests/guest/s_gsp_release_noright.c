// expect-stop: ReleaseRight without the rendering rights
#include "gsp_test.h"
void test_main(void) {   // Only rights that are held can be released
  const uint32_t gsp = gsp_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00170000u;                               // ReleaseRight
  struct Regs r = {{gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  PASS("s_gsp_release_noright");   // reaching this line is the failure
}
