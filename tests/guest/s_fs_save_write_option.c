// expect-stop: FSFile Write option 0x0
// save-file: guest save data
#include "save_test.h"
void test_main(void) {   // WriteOption 0 (no Flush): the game sends 0x101 only
  static uint8_t path[32];
  const uint32_t fs = sv_session();
  sv_open_file(fs, sv_save_archive(fs), 6, 4, path, sv_utf16(path, 0, "/read.bin"));
  uint32_t* cmd = t_cmd();
  CHECK(cmd[1] == 0);
  const uint32_t file = cmd[3];
  static uint32_t four = 0x01020304;
  cmd[0] = 0x08030102u; cmd[1] = 0; cmd[2] = 0; cmd[3] = 4; cmd[4] = 0; cmd[5] = 0x4A;
  cmd[6] = (uint32_t)&four;
  sv_send(file);
  PASS("s_fs_save_write_option");   // reaching this line is the failure
}
