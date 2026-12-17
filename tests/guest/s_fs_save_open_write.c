// expect-stop: OpenFile open flags 0x00000002 attributes 0x00000000
#include "save_test.h"
static uint16_t path[4];
void test_main(void) {
  const uint32_t fs = save_start();
  const uint64_t archive = save_open_archive(fs);
  const uint32_t bytes = save_utf16("/x", path);
  save_open_request(fs, archive, 4, bytes, (bytes << 14) | 2, (uint32_t)path, 2, 0);
  PASS("s_fs_save_open_write");  // reaching this line is the failure
}
