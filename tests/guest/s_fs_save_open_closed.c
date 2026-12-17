// expect-stop: OpenFile archive 0x1: not open
#include "save_test.h"
void test_main(void) {   // OpenFile in an archive already closed
  static uint8_t path[32];
  const uint32_t fs = sv_session();
  const uint32_t a = sv_save_archive(fs);
  sv_close_archive(fs, a);
  sv_open_file(fs, a, 1, 4, path, sv_utf16(path, 0, "/read.bin"));
  PASS("s_fs_save_open_closed");   // reaching this line is the failure
}
