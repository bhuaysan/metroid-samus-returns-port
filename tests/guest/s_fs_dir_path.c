// expect-stop: OpenDirectory path 0x0078 0x0000: not the archive root
#include "save_test.h"
void test_main(void) {   // UTF16 "x" + NUL, not the archive root "/"
  static uint8_t path[4] = {'x', 0, 0, 0};
  const uint32_t fs = sv_session();
  sv_open_dir(fs, sv_save_archive(fs), 4, path, 4);
  PASS("s_fs_dir_path");  // reaching this line is the failure
}
