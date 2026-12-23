// expect-stop: CreateDirectory path character 1 of 4: 0x002f
#include "save_test.h"
void test_main(void) {   // not seen in CreateDirectory
  static uint8_t path[32];
  const uint32_t fs = sv_session();
  sv_create_dir(fs, sv_save_archive(fs), 0, 4, path, sv_utf16(path, 0, "//d/"));
  PASS("s_fs_create_double_slash");   // reaching this line is the failure
}
