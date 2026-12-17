// expect-stop: APT:A SetScreenCapturePostPermission permission 4
#include "apt_test.h"

// SetScreenCapturePostPermission refuses a value outside the game's 0 and the page's 1-3.
void test_main(void) {
  const uint32_t apt = apt_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00550040u;
  cmd[1] = 4;
  struct Regs r = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  PASS("s_apt_screen_capture_other");   // reaching this line is the failure
}
