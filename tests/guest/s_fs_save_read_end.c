// expect-stop: FSFile Read 0x8 bytes at 0xc beyond the save file (0x10 bytes)
// save-file: guest save data
#include "save_test.h"
void test_main(void) {   // 4 bytes inside the 16-byte file, 4 beyond
  static uint8_t path[32];
  static uint8_t buf[8];
  const uint32_t fs = sv_session();
  sv_open_file(fs, sv_save_archive(fs), 1, 4, path, sv_utf16(path, 0, "/read.bin"));
  uint32_t* cmd = t_cmd();
  const uint32_t file = cmd[3];
  cmd[0] = 0x080200C2u; cmd[1] = 12; cmd[2] = 0; cmd[3] = 8; cmd[4] = (8u << 4) | 0xC;
  cmd[5] = (uint32_t)buf;
  sv_send(file);
  PASS("s_fs_save_read_end");   // reaching this line is the failure
}
