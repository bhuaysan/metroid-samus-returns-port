// expect-stop: FSFile GetSize on a RomFS file
#include "fs_test.h"
static const uint32_t zeros[3] = {0, 0, 0};
static const uint8_t empty[1] = {0};
static uint32_t open_romfs(uint32_t fs) {             // as t_fs_open.c, which checks the reply
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x08030204u;
  cmd[1] = 0;
  cmd[2] = 3;
  cmd[3] = 1;
  cmd[4] = 1;
  cmd[5] = 2;
  cmd[6] = 12;
  cmd[7] = 1;
  cmd[8] = 0;
  cmd[9] = (1u << 14) | 0x802;
  cmd[10] = (uint32_t)empty;
  cmd[11] = (12u << 14) | 2;
  cmd[12] = (uint32_t)zeros;
  fs_send(fs);
  CHECK(cmd[1] == 0);
  return cmd[3];
}
void test_main(void) {   // GetSize was not seen on the RomFS
  const uint32_t file = open_romfs(fs_session());
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x08040000u;
  fs_send(file);
  PASS("s_fs_romfs_get_size");   // reaching this line is the failure
}
