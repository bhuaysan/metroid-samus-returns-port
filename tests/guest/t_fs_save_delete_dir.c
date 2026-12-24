// save-planted: slot/one.bin first planted file
// save-planted: other/two.bin the second
#include "save_test.h"

// A save slot erased as the game does it: the directory opens without its last '/', its file
// is deleted, DeleteDirectory removes it, ControlArchive commits. Then it opens as a missing
// directory and can be made again; the other slot stays. run.sh checks the host directory.
static uint8_t path[64];

static void open_and_close(uint32_t fs, uint32_t archive, const char* name) {
  uint32_t* cmd = t_cmd();
  sv_open_dir(fs, archive, 4, path, sv_utf16(path, 0, name));
  CHECK(cmd[0] == 0x080b0042u && cmd[1] == 0);
  const uint32_t dir = cmd[3];
  sv_dir_close(dir);
  CHECK(cmd[1] == 0);
  struct Regs h = {{dir, 0, 0, 0, 0, 0}};
  svc_call(0x23, &h);                                 // CloseHandle
  CHECK(h.r[0] == 0);
}

void test_main(void) {
  const uint32_t fs = sv_session();
  const uint32_t archive = sv_save_archive(fs);
  uint32_t* cmd = t_cmd();
  open_and_close(fs, archive, "/slot");
  const uint32_t bytes = sv_utf16(path, 0, "/slot/one.bin");
  cmd[0] = 0x08040142u; cmd[1] = 0; cmd[2] = archive; cmd[3] = 0; cmd[4] = 4; cmd[5] = bytes;
  cmd[6] = (bytes << 14) | 2; cmd[7] = (uint32_t)path;
  sv_send(fs);                                        // DeleteFile
  CHECK(cmd[1] == 0);
  sv_delete_dir(fs, archive, path, sv_utf16(path, 0, "/slot"));
  CHECK(cmd[0] == 0x08060040u && cmd[1] == 0);
  sv_open_dir(fs, archive, 4, path, sv_utf16(path, 0, "/slot"));
  CHECK(cmd[1] == 0xC8804478u);
  static volatile uint8_t in = 0, out = 0;
  cmd[0] = 0x080D0144u; cmd[1] = archive; cmd[2] = 0; cmd[3] = 0; cmd[4] = 1; cmd[5] = 1;
  cmd[6] = 0x1A; cmd[7] = (uint32_t)&in; cmd[8] = 0x1C; cmd[9] = (uint32_t)&out;
  sv_send(fs);                                        // ControlArchive: commit
  CHECK(cmd[1] == 0);
  sv_create_dir(fs, archive, 0, 4, path, sv_utf16(path, 0, "/slot/"));
  CHECK(cmd[1] == 0);
  sv_delete_dir(fs, archive, path, sv_utf16(path, 0, "/slot/"));
  CHECK(cmd[1] == 0);
  cmd[0] = 0x080D0144u; cmd[1] = archive; cmd[2] = 0; cmd[3] = 0; cmd[4] = 1; cmd[5] = 1;
  cmd[6] = 0x1A; cmd[7] = (uint32_t)&in; cmd[8] = 0x1C; cmd[9] = (uint32_t)&out;
  sv_send(fs);
  CHECK(cmd[1] == 0);
  sv_close_archive(fs, archive);
  CHECK(cmd[1] == 0);
  PASS("fs_save_delete_dir");
}
