// expect-stop: OpenFile path character 9 of 9: 0x0058
#include "save_test.h"
void test_main(void) {   // a path whose last character is not the terminator
  static uint8_t path[32];
  const uint32_t fs = sv_session();
  sv_utf16(path, 0, "/read.binX");                     // 11 characters with the 0
  sv_open_file(fs, sv_save_archive(fs), 1, 4, path, 20); // the size leaves the 0 out
  PASS("s_fs_save_open_unterminated");   // reaching this line is the failure
}
