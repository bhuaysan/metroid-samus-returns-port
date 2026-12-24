// expect-stop: DeleteDirectory /out: not a directory
// save-outlink: out
#include "save_test.h"
void test_main(void) {   // a link to a directory outside the save: not followed
  static uint8_t path[32];
  const uint32_t fs = sv_session();
  sv_delete_dir(fs, sv_save_archive(fs), path, sv_utf16(path, 0, "/out"));
  PASS("s_fs_delete_dir_link");   // reaching this line is the failure
}
