#include "save_test.h"

// FSFile SetSize and Write on a SaveData file created by FS:OpenFile with Write|Create
// (3dbrew "FSFile:SetSize", https://www.3dbrew.org/wiki/FSFile:SetSize, and "FSFile:Write",
// https://www.3dbrew.org/wiki/FSFile:Write), committed by ControlArchive ("FS:ControlArchive",
// https://www.3dbrew.org/wiki/FS:ControlArchive). The host leaves savedata/new.bin with the
// written bytes; run.sh checks it.
static uint8_t data[SAVE_FILE_SIZE];

void test_main(void) {
  const uint32_t fs = save_start();
  const uint64_t archive = save_open_archive(fs);
  const uint32_t file = save_open_file(fs, archive, "/new.bin", 6);

  save_set_size(file, SAVE_FILE_SIZE);
  save_fill_pattern(data, sizeof data);
  CHECK(save_write(file, 0, SAVE_FILE_SIZE, data) == SAVE_FILE_SIZE);
  save_close_file(file);

  save_control_archive(fs, archive);
  save_close_archive(fs, archive);
  PASS("fs_save_write");
}
