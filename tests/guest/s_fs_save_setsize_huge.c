// expect-stop: FSFile SetSize 0x100001: above 0x100000
#include "save_test.h"
void test_main(void) {   // SetSize beyond the largest save file this archive holds
  static uint8_t path[32];
  const uint32_t fs = sv_session();
  sv_open_file(fs, sv_save_archive(fs), 6, 4, path, sv_utf16(path, 0, "/new.bin"));
  uint32_t* cmd = t_cmd();
  CHECK(cmd[1] == 0);
  const uint32_t file = cmd[3];
  cmd[0] = 0x08050080u; cmd[1] = 0x100001; cmd[2] = 0;
  sv_send(file);
  PASS("s_fs_save_setsize_huge");   // reaching this line is the failure
}
