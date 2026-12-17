// expect-stop: OpenFile 0x1: not open
#include "save_test.h"
static uint16_t path[4];
void test_main(void) {
  const uint32_t fs = save_start();
  const uint64_t archive = save_open_archive(fs);
  save_close_archive(fs, archive);
  const uint32_t bytes = save_utf16("/x", path);
  save_open_request(fs, archive, 4, bytes, (bytes << 14) | 2, (uint32_t)path, 1, 0);
  PASS("s_fs_save_open_closed");  // reaching this line is the failure
}
