// expect-stop: save path type 3
#include "save_test.h"
static const uint16_t path[2] = {'/', 0};
void test_main(void) {
  const uint32_t fs = save_start();
  const uint64_t archive = save_open_archive(fs);
  save_open_request(fs, archive, 3, 2, (2u << 14) | 2, (uint32_t)path, 1, 0);
  PASS("s_fs_save_open_ascii");  // reaching this line is the failure
}
