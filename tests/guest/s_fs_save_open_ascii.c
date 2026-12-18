// expect-stop: OpenFile path type 3 size 10
#include "save_test.h"
void test_main(void) {   // an ASCII path: the game sends UTF16
  static const char path[] = "/read.bin";
  const uint32_t fs = sv_session();
  sv_open_file(fs, sv_save_archive(fs), 1, 3, path, sizeof path);
  PASS("s_fs_save_open_ascii");   // reaching this line is the failure
}
