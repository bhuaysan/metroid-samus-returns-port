// expect-stop: OpenFile path /a/b/c: more than one directory level
#include "save_test.h"
void test_main(void) {   // two directory levels below the root
  static uint8_t path[32];
  const uint32_t fs = sv_session();
  sv_open_file(fs, sv_save_archive(fs), 1, 4, path, sv_utf16(path, 0, "/a/b/c"));
  PASS("s_fs_save_open_subdir");   // reaching this line is the failure
}
