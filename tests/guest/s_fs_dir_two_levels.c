// expect-stop: OpenDirectory path /a/b/: more than one directory level
#include "save_test.h"
void test_main(void) {   // two directory levels below the root
  static uint8_t path[32];
  const uint32_t fs = sv_session();
  sv_open_dir(fs, sv_save_archive(fs), 4, path, sv_utf16(path, 0, "/a/b/"));
  PASS("s_fs_dir_two_levels");   // reaching this line is the failure
}
