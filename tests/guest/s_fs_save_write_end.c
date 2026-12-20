// expect-stop: FSFile Write 0x4 bytes at 0x1 beyond the save file (0x0 bytes)
#include "save_test.h"
void test_main(void) {   // Write starting past the end of a new, empty file (no SetSize first)
  static uint8_t path[32];
  const uint32_t fs = sv_session();
  sv_open_file(fs, sv_save_archive(fs), 6, 4, path, sv_utf16(path, 0, "/new.bin"));
  uint32_t* cmd = t_cmd();
  CHECK(cmd[1] == 0);
  const uint32_t file = cmd[3];
  static uint32_t four = 0x01020304;
  cmd[0] = 0x08030102u; cmd[1] = 1; cmd[2] = 0; cmd[3] = 4; cmd[4] = 0x101; cmd[5] = 0x4A;
  cmd[6] = (uint32_t)&four;
  sv_send(file);
  PASS("s_fs_save_write_end");   // reaching this line is the failure
}
