// expect-stop: OpenFile path character 2 of 4: 0x002f
#include "save_test.h"
void test_main(void) {   // a directory below the root
  static uint8_t path[32];
  const uint32_t fs = sv_session();
  sv_open_file(fs, sv_save_archive(fs), 1, 4, path, sv_utf16(path, 0, "/a/b"));
  PASS("s_fs_save_open_subdir");   // reaching this line is the failure
}
