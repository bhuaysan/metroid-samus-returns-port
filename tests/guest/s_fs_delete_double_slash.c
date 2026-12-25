// expect-stop: DeleteFile path character 1 of 8: 0x002f
#include "save_test.h"
void test_main(void) {   // not seen in DeleteFile
  static uint8_t path[32];
  const uint32_t fs = sv_session();
  uint32_t* cmd = t_cmd();
  const uint32_t archive = sv_save_archive(fs), bytes = sv_utf16(path, 0, "//d/file");
  cmd[0] = 0x08040142u; cmd[1] = 0; cmd[2] = archive; cmd[3] = 0; cmd[4] = 4; cmd[5] = bytes;
  cmd[6] = (bytes << 14) | 2; cmd[7] = (uint32_t)path;
  sv_send(fs);
  PASS("s_fs_delete_double_slash");   // reaching this line is the failure
}
