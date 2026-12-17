// expect-stop: service fs:USER command 0x08020082
#include "fs_test.h"
void test_main(void) {
  const uint32_t fs = fs_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x08020082u;  // not answered
  fs_send(fs);
  PASS("s_fs_no_commands");  // reaching this line is the failure
}
