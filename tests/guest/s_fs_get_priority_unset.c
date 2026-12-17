// expect-stop: fs:USER GetPriority before SetPriority
#include "fs_test.h"

void test_main(void) {
  const uint32_t fs = fs_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x08630000u;  // GetPriority before any SetPriority
  fs_send(fs);
  PASS("s_fs_get_priority_unset");  // reaching this line is the failure
}
