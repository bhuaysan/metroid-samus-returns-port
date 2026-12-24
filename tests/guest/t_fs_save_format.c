// save-planted: kept/one.bin first planted file
// save-planted: kept/two.bin the second
// save-planted: root.bin at the root
// save-planted: .hidden a name OpenFile would refuse
#include "save_test.h"

// FormatSaveData of the SaveData archive with a changed and uncommitted archive open: the
// reply, then the planted files and directory are gone, the same handle still works (the root
// lists nothing, a directory and a file are made again), nothing was left to commit, and a
// second format of the new content answers too. run.sh checks the host directory afterwards.
static uint8_t path[64];
static uint8_t entries[0x228];

static uint32_t root_entries(uint32_t fs, uint32_t archive) {
  uint32_t* cmd = t_cmd();
  sv_open_dir(fs, archive, 4, path, sv_utf16(path, 0, "/"));
  CHECK(cmd[0] == 0x080b0042u && cmd[1] == 0);
  const uint32_t dir = cmd[3];
  sv_dir_read(dir, 1, entries);
  CHECK(cmd[1] == 0);
  const uint32_t n = cmd[2];
  sv_dir_close(dir);
  CHECK(cmd[1] == 0);
  struct Regs h = {{dir, 0, 0, 0, 0, 0}};
  svc_call(0x23, &h);                                 // CloseHandle
  CHECK(h.r[0] == 0);
  return n;
}

static void make_file(uint32_t fs, uint32_t archive, const char* name) {
  uint32_t* cmd = t_cmd();
  sv_open_file(fs, archive, 6, 4, path, sv_utf16(path, 0, name));
  CHECK(cmd[0] == 0x08020042u && cmd[1] == 0);
  const uint32_t file = cmd[3];
  cmd[0] = 0x08080000u;                               // Close, then CloseHandle
  sv_send(file);
  CHECK(cmd[1] == 0);
  struct Regs h = {{file, 0, 0, 0, 0, 0}};
  svc_call(0x23, &h);
  CHECK(h.r[0] == 0);
}

void test_main(void) {
  const uint32_t fs = sv_session();
  const uint32_t archive = sv_save_archive(fs);
  uint32_t* cmd = t_cmd();
  make_file(fs, archive, "/new.bin");                 // the archive now has uncommitted changes

  sv_format(fs, 4);
  CHECK(cmd[0] == 0x084C0040u && cmd[1] == 0);
  CHECK(root_entries(fs, archive) == 0);
  sv_open_file(fs, archive, 1, 4, path, sv_utf16(path, 0, "/root.bin"));
  CHECK(cmd[0] == 0x08020040u && cmd[1] == 0xC8804478u);

  sv_create_dir(fs, archive, 0, 4, path, sv_utf16(path, 0, "/kept/"));
  CHECK(cmd[1] == 0);
  make_file(fs, archive, "/kept/one.bin");
  sv_format(fs, 4);
  CHECK(cmd[0] == 0x084C0040u && cmd[1] == 0);
  CHECK(root_entries(fs, archive) == 0);

  sv_create_dir(fs, archive, 0, 4, path, sv_utf16(path, 0, "/again/"));
  CHECK(cmd[1] == 0);
  make_file(fs, archive, "/again/after.bin");
  sv_format(fs, 4);
  CHECK(cmd[1] == 0);
  sv_close_archive(fs, archive);                      // nothing left to commit
  CHECK(cmd[1] == 0);

  const uint32_t again = sv_save_archive(fs);         // and a new mount works
  make_file(fs, again, "/last.bin");
  cmd[0] = 0x080D0144u; cmd[1] = again; cmd[2] = 0; cmd[3] = 0; cmd[4] = 1; cmd[5] = 1;
  static volatile uint8_t in = 0, out = 0;
  cmd[6] = 0x1A; cmd[7] = (uint32_t)&in; cmd[8] = 0x1C; cmd[9] = (uint32_t)&out;
  sv_send(fs);                                        // ControlArchive: commit
  CHECK(cmd[1] == 0);
  sv_close_archive(fs, again);
  CHECK(cmd[1] == 0);
  PASS("fs_save_format");
}
