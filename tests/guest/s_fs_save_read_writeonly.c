// expect-stop: file command 0x080200c2 on a file opened with flags 0x6
#include "save_test.h"
void test_main(void) {   // Read from a file opened Write|Create
  static uint8_t path[32];
  const uint32_t fs = sv_session();
  sv_open_file(fs, sv_save_archive(fs), 6, 4, path, sv_utf16(path, 0, "/new.bin"));
  uint32_t* cmd = t_cmd();
  CHECK(cmd[1] == 0);
  const uint32_t file = cmd[3];
  static uint32_t four;
  cmd[0] = 0x080200C2u; cmd[1] = 0; cmd[2] = 0; cmd[3] = 0; cmd[4] = 0xC; cmd[5] = (uint32_t)&four;
  sv_send(file);
  PASS("s_fs_save_read_writeonly");   // reaching this line is the failure
}
