// expect-stop: fs:USER SetPriority priority 0x00000001
#include "fs_test.h"
void test_main(void) {
  const uint32_t fs = fs_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x08620040u;
  cmd[1] = 1;  // not the game's Priority 0
  fs_send(fs);
  PASS("s_fs_set_priority");  // reaching this line is the failure
}
