// expect-stop: CloseArchive 0x1: not open
#include "save_test.h"
void test_main(void) {   // the second CloseArchive of one handle
  const uint32_t fs = sv_session();
  const uint32_t a = sv_save_archive(fs);
  sv_close_archive(fs, a);
  sv_close_archive(fs, a);
  PASS("s_fs_save_close_twice");   // reaching this line is the failure
}
