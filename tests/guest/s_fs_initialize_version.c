// expect-stop: fs:USER InitializeWithSdkVersion version 0x00000000
#include "fs_test.h"
void test_main(void) {
  const uint32_t fs = fs_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x08610042u;
  cmd[1] = 0;     // not this title's Version 0x0b0502c8
  cmd[2] = 0x20;  // ProcessId Header
  cmd[3] = 0;
  fs_send(fs);
  PASS("s_fs_initialize_version");  // reaching this line is the failure
}
