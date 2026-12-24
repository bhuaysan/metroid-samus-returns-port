// expect-stop: DeleteDirectory path /: not a directory below the root
#include "save_test.h"
void test_main(void) {
  static uint8_t path[32];
  const uint32_t fs = sv_session();
  sv_delete_dir(fs, sv_save_archive(fs), path, sv_utf16(path, 0, "/"));
  PASS("s_fs_delete_dir_root");   // reaching this line is the failure
}
