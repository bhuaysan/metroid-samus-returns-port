// expect-stop: CreateDirectory attributes 0x00000001
#include "save_test.h"
void test_main(void) {   // CreateDirectory with attributes 1
  static uint8_t path[32];
  const uint32_t fs = sv_session();
  sv_create_dir(fs, sv_save_archive(fs), 1, 4, path, sv_utf16(path, 0, "/dir/"));
  PASS("s_fs_create_attributes");   // reaching this line is the failure
}
