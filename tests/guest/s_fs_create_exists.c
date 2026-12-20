// expect-stop: CreateDirectory /dir/: already exists
#include "save_test.h"
void test_main(void) {   // CreateDirectory of a directory that already exists
  static uint8_t path[32];
  const uint32_t fs = sv_session();
  const uint32_t archive = sv_save_archive(fs);
  const uint32_t bytes = sv_utf16(path, 0, "/dir/");
  sv_create_dir(fs, archive, 0, 4, path, bytes);
  CHECK(t_cmd()[0] == 0x08090040u && t_cmd()[1] == 0);
  sv_create_dir(fs, archive, 0, 4, path, bytes);
  PASS("s_fs_create_exists");   // reaching this line is the failure
}
