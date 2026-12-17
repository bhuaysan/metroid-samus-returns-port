// expect-stop: OpenFile open flags 0x2 attributes 0x0
#include "save_test.h"
void test_main(void) {   // Write alone: the game sends Read (1) or Write|Create (6)
  static uint8_t path[32];
  const uint32_t fs = sv_session();
  sv_open_file(fs, sv_save_archive(fs), 2, 4, path, sv_utf16(path, 0, "/read.bin"));
  PASS("s_fs_save_open_write");   // reaching this line is the failure
}
