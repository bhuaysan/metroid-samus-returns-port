// expect-stop: directory command 0x08010042 after Close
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
  sv_dir_close(dir);
  CHECK(cmd[0] == 0x08020040u && cmd[1] == 0);
  sv_dir_read(dir, 1, entries);   // Read on the closed directory
  PASS("s_fs_dir_after_close");  // reaching this line is the failure
}
