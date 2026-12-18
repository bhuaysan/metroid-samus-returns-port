// expect-stop: service fs:USER directory command 0x08030040
#include "save_test.h"
void test_main(void) {
  static uint8_t root[4];
  const uint32_t root_bytes = sv_utf16(root, 0, "/");
  const uint32_t fs = sv_session();
  const uint32_t archive = sv_save_archive(fs);
  sv_open_dir(fs, archive, 4, root, root_bytes);
  uint32_t* cmd = t_cmd();
  CHECK(cmd[0] == 0x080b0042u && cmd[1] == 0 && cmd[2] == 0x10u && cmd[3] != 0);
  const uint32_t dir = cmd[3];
  cmd[0] = 0x08030040u;   // FSDir SetPriority, not implemented
  sv_send(dir);
  PASS("s_fs_dir_command");  // reaching this line is the failure
}
