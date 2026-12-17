// expect-stop: CloseArchive 0x2: uncommitted changes
#include "save_test.h"
// A file made in the save archive, then the archive closed without ControlArchive's commit while
// a second handle of it is still open (no stop), then the last one closed: what a console does
// with the uncommitted change is on no saved page, and the game commits first.
void test_main(void) {
  static uint8_t path[32];
  const uint32_t fs = sv_session();
  const uint32_t first = sv_save_archive(fs);
  const uint32_t second = sv_save_archive(fs);
  sv_open_file(fs, second, 6, 4, path, sv_utf16(path, 0, "/new.bin"));
  uint32_t* cmd = t_cmd();
  CHECK(cmd[1] == 0);
  const uint32_t file = cmd[3];
  cmd[0] = 0x08080000u;                               // Close
  sv_send(file);
  CHECK(cmd[1] == 0);
  sv_close_archive(fs, first);
  CHECK(cmd[1] == 0);
  sv_close_archive(fs, second);
  PASS("s_fs_save_close_uncommitted");   // reaching this line is the failure
}
