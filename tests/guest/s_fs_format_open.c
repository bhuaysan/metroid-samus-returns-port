// expect-stop: FormatSaveData: /read.bin still open as a file
// save-file: guest save data
#include "save_test.h"
void test_main(void) {   // a format while a save file session is open
  static uint8_t path[32];
  const uint32_t fs = sv_session();
  const uint32_t archive = sv_save_archive(fs);
  sv_open_file(fs, archive, 1, 4, path, sv_utf16(path, 0, "/read.bin"));
  CHECK(t_cmd()[1] == 0);
  sv_format(fs, 4);
  PASS("s_fs_format_open");   // reaching this line is the failure
}
