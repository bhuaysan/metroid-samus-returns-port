// save-file: save.bin 0x14dc
#include "save_test.h"

// FSFile Read on a SaveData file opened for Read (3dbrew "FSFile:Read",
// https://www.3dbrew.org/wiki/FSFile:Read), plus the not-found result of FS:OpenFile
// (https://www.3dbrew.org/wiki/FS:OpenFile) for a missing name without create.
static uint8_t buf[0x200];

void test_main(void) {
  const uint32_t fs = save_start();
  const uint64_t archive = save_open_archive(fs);
  const uint32_t file = save_open_file(fs, archive, "/save.bin", 1);

  for (uint32_t i = 0; i < sizeof buf; ++i) buf[i] = 0xA5;
  CHECK(save_read(file, 0, 0x100, buf) == 0x100);
  uint8_t want[0x100];
  save_fill_pattern(want, sizeof want);
  for (uint32_t i = 0; i < 0x100; ++i) CHECK(buf[i] == want[i]);
  CHECK(buf[0x100] == 0xA5);

  for (uint32_t i = 0; i < 0x20; ++i) buf[i] = 0xA5;
  CHECK(save_read(file, SAVE_FILE_SIZE - 0x10, 0x10, buf) == 0x10);
  for (uint32_t i = 0; i < 0x10; ++i)
    CHECK(buf[i] == save_pattern(SAVE_FILE_SIZE - 0x10 + i));
  CHECK(buf[0x10] == 0xA5);

  save_close_file(file);

  static uint16_t missing[64];
  const uint32_t bytes = save_utf16("/missing.bin", missing);
  save_open_request(fs, archive, 4, bytes, (bytes << 14) | 2, (uint32_t)missing, 1, 0);
  uint32_t* cmd = t_cmd();
  CHECK(cmd[0] == 0x08020040u);
  CHECK(cmd[1] == 0xC8804478u);

  save_close_archive(fs, archive);
  PASS("fs_save_read");
}
