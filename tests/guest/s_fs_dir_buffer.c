// expect-stop: FSDir Read into 0x1ff80000, 0x228 bytes: read-only memory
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
  sv_dir_read(dir, 1, (void*)0x1FF80000u);   // the read-only configuration page
  PASS("s_fs_dir_buffer");  // reaching this line is the failure
}
