#include "save_test.h"

// fs:USER opens the SaveData archive (3dbrew "FS:OpenArchive",
// https://www.3dbrew.org/wiki/FS:OpenArchive) and closes it again ("FS:CloseArchive",
// https://www.3dbrew.org/wiki/FS:CloseArchive): the reply carries the u64 handle in words 2-3,
// two handles stay distinct, and closing both with no change succeeds.
void test_main(void) {
  const uint32_t fs = save_start();
  const uint64_t first = save_open_archive(fs);
  const uint64_t second = save_open_archive(fs);
  CHECK(second != first);
  save_close_archive(fs, first);
  save_close_archive(fs, second);
  const uint64_t again = save_open_archive(fs);
  CHECK(again != first && again != second);
  save_control_archive(fs, again);
  save_close_archive(fs, again);
  PASS("fs_save_archive");
}
