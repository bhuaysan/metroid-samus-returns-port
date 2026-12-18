// expect-stop: DeleteFile /read.bin: still open as a file
// save-file: guest save data
#include "save_test.h"
void test_main(void) {   // DeleteFile of a file that still has an open session
  static uint8_t path[32];
  const uint32_t fs = sv_session();
  const uint32_t archive = sv_save_archive(fs);
  const uint32_t bytes = sv_utf16(path, 0, "/read.bin");
  sv_open_file(fs, archive, 1, 4, path, bytes);
  CHECK(t_cmd()[1] == 0);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x08040142u; cmd[1] = 0; cmd[2] = archive; cmd[3] = 0; cmd[4] = 4; cmd[5] = bytes;
  cmd[6] = (bytes << 14) | 2; cmd[7] = (uint32_t)path;
  sv_send(fs);
  PASS("s_fs_save_delete_open");   // reaching this line is the failure
}
