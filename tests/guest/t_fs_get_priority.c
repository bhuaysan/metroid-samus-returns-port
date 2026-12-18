#include "fs_test.h"

// fs:USER GetPriority (3dbrew "FS:GetPriority", https://www.3dbrew.org/wiki/FS:GetPriority)
// answers after SetPriority with header 0x08630080, result 0 and priority 0; no word past the
// reply is changed.
void test_main(void) {
  const uint32_t fs = fs_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x08620040u;  // SetPriority
  cmd[1] = 0;            // Priority
  fs_send(fs);
  CHECK(cmd[0] == 0x08620040u);
  CHECK(cmd[1] == 0);
  cmd[0] = 0x08630000u;  // GetPriority
  cmd[1] = 0xA5A55A5Au;
  cmd[2] = 0x5A5AA5A5u;
  cmd[3] = 0xDEADBEEFu;
  cmd[4] = 0x12345678u;
  fs_send(fs);
  CHECK(cmd[0] == 0x08630080u);  // command 0x863, 2 normal words
  CHECK(cmd[1] == 0);            // result
  CHECK(cmd[2] == 0);            // priority
  CHECK(cmd[3] == 0xDEADBEEFu);
  CHECK(cmd[4] == 0x12345678u);
  PASS("fs_get_priority");
}
