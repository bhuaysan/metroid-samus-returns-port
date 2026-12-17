#include "fs_test.h"

// fs:USER SetPriority (https://www.3dbrew.org/wiki/FS:SetPriority) accepts the game's priority
// 0, answers with header 0x08620040 and result 0, and writes no word beyond the result.
void test_main(void) {
  const uint32_t fs = fs_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x08620040u;  // SetPriority
  cmd[1] = 0;            // Priority
  cmd[2] = 0xA5A55A5Au;
  fs_send(fs);
  CHECK(cmd[0] == 0x08620040u);
  CHECK(cmd[1] == 0);
  CHECK(cmd[2] == 0xA5A55A5Au);
  PASS("fs_set_priority");
}
