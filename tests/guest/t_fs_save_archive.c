#include "save_test.h"

// fs:USER OpenArchive of archive 4 SaveData with an EMPTY path succeeds, including the first
// time when it makes the archive directory, which is left empty. Each open gives a new u64
// handle, CloseArchive takes it back, and a file that is not there answers 0xC8804478.
void test_main(void) {
  const uint32_t fs = sv_session();
  const uint32_t a = sv_save_archive(fs);
  const uint32_t b = sv_save_archive(fs);             // open twice, as the game's threads do
  CHECK(b != a);

  static uint8_t path[32];
  const uint32_t bytes = sv_utf16(path, 1, "/none.bin");   // at an odd address
  sv_open_file(fs, a, 1, 4, path + 1, bytes);
  CHECK(t_cmd()[0] == 0x08020040u);                   // header only, no handle
  CHECK(t_cmd()[1] == 0xC8804478u);                   // "Object doesn't exist"

  sv_close_archive(fs, a);
  CHECK(t_cmd()[0] == 0x080E0040u && t_cmd()[1] == 0);
  sv_close_archive(fs, b);
  CHECK(t_cmd()[0] == 0x080E0040u && t_cmd()[1] == 0);
  const uint32_t c = sv_save_archive(fs);             // the directory exists now
  CHECK(c != a && c != b);
  PASS("fs_save_archive");
}
