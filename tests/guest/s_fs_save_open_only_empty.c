// expect-stop: OpenFile path /: not a file path
#include "save_test.h"
void test_main(void) {   // nothing after the empty first component
  static uint8_t path[32];
  const uint32_t fs = sv_session();
  sv_open_file(fs, sv_save_archive(fs), 1, 4, path, sv_utf16(path, 0, "//"));
  PASS("s_fs_save_open_only_empty");   // reaching this line is the failure
}
