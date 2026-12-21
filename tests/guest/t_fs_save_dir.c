#include "save_test.h"

// fs:USER SaveData one directory level: a missing directory's OpenDirectory answers a failure;
// CreateDirectory makes "/sav/"; OpenDirectory of the empty directory lists nothing; OpenFile
// with Write|Create makes "/sav/data.bin"; DeleteFile removes "/sav/gone.bin"; the root's
// listing has one entry, the directory.
static uint8_t entries[2 * 0x228];

static uint32_t entry_name_is(const uint8_t* e, const char* name) {
  for (uint32_t i = 0; i < 0x20C / 2; ++i) {
    const uint16_t unit = (uint16_t)e[2 * i] | ((uint16_t)e[2 * i + 1] << 8);
    const uint8_t want = (uint8_t)name[i];
    if (unit != want) return 0;
    if (want == 0) return 1;
  }
  return 0;
}

static void close_dir(uint32_t dir) {
  uint32_t* cmd = t_cmd();
  sv_dir_close(dir);
  CHECK(cmd[0] == 0x08020040u && cmd[1] == 0);
  struct Regs h = {{dir, 0, 0, 0, 0, 0}};
  svc_call(0x23, &h);                                // CloseHandle
  CHECK(h.r[0] == 0);
}

void test_main(void) {
  static uint8_t dir_path[32], file_path[32];
  const uint32_t dir_bytes = sv_utf16(dir_path, 0, "/sav/");
  const uint32_t file_bytes = sv_utf16(file_path, 0, "/sav/data.bin");
  const uint32_t fs = sv_session();
  const uint32_t archive = sv_save_archive(fs);
  uint32_t* cmd = t_cmd();

  // A missing directory: failure result, no moved handle.
  sv_open_dir(fs, archive, 4, dir_path, dir_bytes);
  CHECK(cmd[0] == 0x080b0040u && cmd[1] == 0xC8804478u);

  // CreateDirectory: result 0, no handle or descriptor.
  sv_create_dir(fs, archive, 0, 4, dir_path, dir_bytes);
  CHECK(cmd[0] == 0x08090040u && cmd[1] == 0);

  // The new directory opens; its empty listing reads no entries.
  sv_open_dir(fs, archive, 4, dir_path, dir_bytes);
  CHECK(cmd[0] == 0x080b0042u && cmd[1] == 0 && cmd[2] == 0x10u);
  const uint32_t dir = cmd[3];
  CHECK(dir != 0 && dir != fs && dir != archive);
  for (uint32_t i = 0; i < sizeof entries; ++i) entries[i] = 0xA5;
  sv_dir_read(dir, 1, entries);
  CHECK(cmd[0] == 0x08010080u && cmd[1] == 0 && cmd[2] == 0);
  CHECK(entries[0] == 0xA5);
  close_dir(dir);

  // OpenFile with Write|Create makes the file inside the directory.
  sv_open_file(fs, archive, 6, 4, file_path, file_bytes);
  CHECK(cmd[0] == 0x08020042u && cmd[1] == 0 && cmd[2] == 0x10u && cmd[3] != 0);
  const uint32_t file = cmd[3];
  cmd[0] = 0x08080000u;                              // Close
  sv_send(file);
  CHECK(cmd[0] == 0x08080040u && cmd[1] == 0);
  struct Regs h = {{file, 0, 0, 0, 0, 0}};
  svc_call(0x23, &h);                                // CloseHandle
  CHECK(h.r[0] == 0);

  // DeleteFile takes the same one-level path; the deleted file then cannot be opened.
  static uint8_t gone_path[32];
  const uint32_t gone_bytes = sv_utf16(gone_path, 0, "/sav/gone.bin");
  sv_open_file(fs, archive, 6, 4, gone_path, gone_bytes);
  CHECK(cmd[0] == 0x08020042u && cmd[1] == 0 && cmd[2] == 0x10u && cmd[3] != 0);
  const uint32_t gone = cmd[3];
  cmd[0] = 0x08080000u;                              // Close
  sv_send(gone);
  CHECK(cmd[0] == 0x08080040u && cmd[1] == 0);
  struct Regs gh = {{gone, 0, 0, 0, 0, 0}};
  svc_call(0x23, &gh);                               // CloseHandle
  CHECK(gh.r[0] == 0);
  cmd[0] = 0x08040142u; cmd[1] = 0; cmd[2] = archive; cmd[3] = 0; cmd[4] = 4;
  cmd[5] = gone_bytes; cmd[6] = (gone_bytes << 14) | 2; cmd[7] = (uint32_t)gone_path;
  sv_send(fs);
  CHECK(cmd[0] == 0x08040040u && cmd[1] == 0);
  sv_open_file(fs, archive, 1, 4, gone_path, gone_bytes);
  CHECK(cmd[0] == 0x08020040u && cmd[1] == 0xC8804478u);

  // The root lists the directory with the Is Directory attribute and size 0.
  static uint8_t root[4];
  const uint32_t root_bytes = sv_utf16(root, 0, "/");
  sv_open_dir(fs, archive, 4, root, root_bytes);
  CHECK(cmd[0] == 0x080b0042u && cmd[1] == 0 && cmd[2] == 0x10u);
  const uint32_t root_dir = cmd[3];
  for (uint32_t i = 0; i < sizeof entries; ++i) entries[i] = 0xA5;
  sv_dir_read(root_dir, 2, entries);
  CHECK(cmd[0] == 0x08010080u && cmd[1] == 0 && cmd[2] == 1);
  CHECK(entry_name_is(entries, "sav"));
  CHECK(entries[0x21A] == 1 && entries[0x21B] == 0);  // Always 1, Reserved
  for (uint32_t i = 0x20C; i < 0x21A; ++i) CHECK(entries[i] == 0);
  CHECK(entries[0x21C] == 1 && entries[0x21D] == 0 && entries[0x21E] == 0 &&
        entries[0x21F] == 0);                       // Attributes: bit 0 Is Directory
  for (uint32_t i = 0; i < 8; ++i) CHECK(entries[0x220 + i] == 0);   // Entry Size 0
  for (uint32_t i = 0x228; i < sizeof entries; ++i) CHECK(entries[i] == 0xA5);
  close_dir(root_dir);

  static volatile uint8_t in = 0, out = 0;
  cmd[0] = 0x080D0144u; cmd[1] = archive; cmd[2] = 0; cmd[3] = 0; cmd[4] = 1; cmd[5] = 1;
  cmd[6] = 0x1A; cmd[7] = (uint32_t)&in; cmd[8] = 0x1C; cmd[9] = (uint32_t)&out;
  sv_send(fs);                                       // ControlArchive: commit
  CHECK(cmd[0] == 0x080D0040u && cmd[1] == 0);
  sv_close_archive(fs, archive);
  CHECK(cmd[1] == 0);
  PASS("fs_save_dir");
}
