// expect-stop: OpenFileDirectly archive 0x00000004
#include "fs_test.h"
static const uint32_t path[3] = {0, 0, 0};
void test_main(void) {
  const uint32_t fs = fs_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x08030204u; cmd[1] = 0; cmd[2] = 4; cmd[3] = 1; cmd[4] = 1; cmd[5] = 2; cmd[6] = 12;
  cmd[7] = 1; cmd[8] = 0; cmd[9] = 0x4802; cmd[10] = (uint32_t)path; cmd[11] = 0x30002;
  cmd[12] = (uint32_t)path;                     // archive 0x4, SaveData
  fs_send(fs);
  PASS("s_fs_open_archive");  // reaching this line is the failure
}
