#include "apt_test.h"

// SetScreenCapturePostPermission accepts the game's 0 and the page's 1-3, replies with the
// result only, and changes nothing.
void test_main(void) {
  const uint32_t apt = apt_session();
  uint32_t* cmd = t_cmd();
  for (uint32_t permission = 0; permission <= 3; ++permission) {
    cmd[0] = 0x00550040u;
    cmd[1] = permission;
    cmd[2] = 0xA5A5A5A5u;
    struct Regs r = {{apt, 0, 0, 0, 0, 0}};
    svc_call(0x32, &r);
    CHECK(r.r[0] == 0);
    CHECK(cmd[0] == 0x00550040u);                     // 1 normal word, no translate words
    CHECK(cmd[1] == 0);                               // result
    CHECK(cmd[2] == 0xA5A5A5A5u);                     // nothing more written
  }
  PASS("apt_screen_capture");
}
