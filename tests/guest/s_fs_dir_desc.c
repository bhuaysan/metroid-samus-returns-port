// expect-stop: FSDir Read descriptor 0x0000228d for 0x228 bytes
#include "save_test.h"
void test_main(void) {
  static uint8_t root[4];
  const uint32_t root_bytes = sv_utf16(root, 0, "/");
  static uint8_t entries[0x228];
  const uint32_t fs = sv_session();
  const uint32_t archive = sv_save_archive(fs);
  sv_open_dir(fs, archive, 4, root, root_bytes);
  uint32_t* cmd = t_cmd();
  CHECK(cmd[0] == 0x080b0042u && cmd[1] == 0 && cmd[2] == 0x10u && cmd[3] != 0);
  const uint32_t dir = cmd[3];
  cmd[0] = 0x08010042u; cmd[1] = 1; cmd[2] = 0x228Du;
  cmd[3] = (uint32_t)entries;   // descriptor not ((1 * 0x228) << 4) | 0xC
  sv_send(dir);
  PASS("s_fs_dir_desc");  // reaching this line is the failure
}
