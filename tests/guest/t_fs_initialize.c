#include "fs_test.h"

// srv: hands out a session to fs:USER, and fs:USER answers InitializeWithSdkVersion
// (https://www.3dbrew.org/wiki/FS:InitializeWithSdkVersion) with header 0x08610040 and result 0.
void test_main(void) {
  const uint32_t fs = fs_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x08610042u;  // InitializeWithSdkVersion
  cmd[1] = 0x0b0502c8u;  // Version
  cmd[2] = 0x20;         // ProcessId Header
  cmd[3] = 0x12345678u;  // ProcessId, left by the kernel and not checked
  fs_send(fs);
  CHECK(cmd[0] == 0x08610040u);  // command 0x861, 1 normal word
  CHECK(cmd[1] == 0);            // result
  PASS("fs_initialize");
}
