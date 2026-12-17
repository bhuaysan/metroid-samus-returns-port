// expect-stop: OpenFile path type 4 size 20
#include "save_test.h"
void test_main(void) {   // a path pointer outside guest memory
  const uint32_t fs = sv_session();
  sv_open_file(fs, sv_save_archive(fs), 1, 4, (const void*)0x00001000u, 20);
  PASS("s_fs_save_open_badptr");   // reaching this line is the failure
}
