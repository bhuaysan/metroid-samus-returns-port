// save-file: delete.bin 0x100
#include "save_test.h"

// FS:DeleteFile (https://www.3dbrew.org/wiki/FS:DeleteFile) removes a SaveData file, marks the
// archive changed, and ControlArchive commits it so CloseArchive is answered.
void test_main(void) {
  static uint16_t path[32];
  const uint32_t fs = save_start();
  const uint64_t archive = save_open_archive(fs);
  const uint32_t bytes = save_utf16("/delete.bin", path);
  save_open_request(fs, archive, 4, bytes, (bytes << 14) | 2, (uint32_t)path, 1, 0);
  uint32_t* cmd = t_cmd();
  CHECK(cmd[0] == 0x08020042u);
  CHECK(cmd[1] == 0);
  const uint32_t file = cmd[3];
  save_close_file(file);

  cmd[0] = 0x08040142u;  // DeleteFile
  cmd[1] = 0;
  cmd[2] = (uint32_t)archive;
  cmd[3] = (uint32_t)(archive >> 32);
  cmd[4] = 4;
  cmd[5] = bytes;
  cmd[6] = (bytes << 14) | 2;
  cmd[7] = (uint32_t)path;
  fs_send(fs);
  CHECK(cmd[0] == 0x08040040u);
  CHECK(cmd[1] == 0);

  save_control_archive(fs, archive);
  save_close_archive(fs, archive);
  PASS("fs_save_delete");
}
