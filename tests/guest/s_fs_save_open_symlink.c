// expect-stop: OpenFile: cannot open
// save-file: guest save data
// save-link: link.bin
#include "save_test.h"
void test_main(void) {   // a host symlink, savedata/link.bin: not followed
  static uint8_t path[32];
  const uint32_t fs = sv_session();
  sv_open_file(fs, sv_save_archive(fs), 1, 4, path, sv_utf16(path, 0, "/link.bin"));
  PASS("s_fs_save_open_symlink");   // reaching this line is the failure
}
