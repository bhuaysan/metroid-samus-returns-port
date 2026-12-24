// expect-stop: DeleteDirectory /slot: not empty
// save-planted: slot/one.bin first planted file
#include "save_test.h"
void test_main(void) {   // a directory with a file in it
  static uint8_t path[32];
  const uint32_t fs = sv_session();
  sv_delete_dir(fs, sv_save_archive(fs), path, sv_utf16(path, 0, "/slot"));
  PASS("s_fs_delete_dir_full");   // reaching this line is the failure
}
