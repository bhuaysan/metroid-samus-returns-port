#include "save_test.h"

// DeleteFile of a root file of the open SaveData archive, by the UTF16 path OpenFile takes.
// The file is made by OpenFile Write|Create, closed, deleted (result 0); a read-only open of it
// then finds nothing (0xC8804478), and a file next to it is still there. Then ControlArchive
// commits and CloseArchive closes the archive.
static uint32_t sv_open(uint32_t fs, uint32_t archive, uint32_t flags, const uint8_t* path,
                        uint32_t bytes) {
  sv_open_file(fs, archive, flags, 4, path, bytes);
  return t_cmd()[3];
}
static void sv_close(uint32_t file) {
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x08080000u;
  sv_send(file);
  CHECK(cmd[1] == 0);
  struct Regs h = {{file, 0, 0, 0, 0, 0}};
  svc_call(0x23, &h);
  CHECK(h.r[0] == 0);
}
static void sv_delete(uint32_t fs, uint32_t archive, const uint8_t* path, uint32_t bytes) {
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x08040142u; cmd[1] = 0; cmd[2] = archive; cmd[3] = 0; cmd[4] = 4; cmd[5] = bytes;
  cmd[6] = (bytes << 14) | 2; cmd[7] = (uint32_t)path;
  sv_send(fs);
}

void test_main(void) {
  static uint8_t gone[32], kept[32];
  const uint32_t gone_n = sv_utf16(gone, 1, "/gone.bin");   // odd address: may be unaligned
  const uint32_t kept_n = sv_utf16(kept, 0, "/kept.bin");
  const uint32_t fs = sv_session();
  const uint32_t archive = sv_save_archive(fs);
  uint32_t* cmd = t_cmd();
  sv_close(sv_open(fs, archive, 6, gone + 1, gone_n));
  sv_close(sv_open(fs, archive, 6, kept, kept_n));
  sv_delete(fs, archive, gone + 1, gone_n);
  CHECK(cmd[0] == 0x08040040u && cmd[1] == 0);
  sv_open_file(fs, archive, 1, 4, gone + 1, gone_n);
  CHECK(cmd[0] == 0x08020040u && cmd[1] == 0xC8804478u);   // it is gone
  uint32_t file = sv_open(fs, archive, 1, kept, kept_n);
  CHECK(cmd[0] == 0x08020042u && cmd[1] == 0);              // its neighbour is not
  sv_close(file);
  static volatile uint8_t in = 0, out = 0;           // ControlArchive: commit, as the game does
  cmd[0] = 0x080D0144u; cmd[1] = archive; cmd[2] = 0; cmd[3] = 0; cmd[4] = 1; cmd[5] = 1;
  cmd[6] = 0x1A; cmd[7] = (uint32_t)&in; cmd[8] = 0x1C; cmd[9] = (uint32_t)&out;
  sv_send(fs);
  CHECK(cmd[1] == 0);
  sv_close_archive(fs, archive);
  CHECK(cmd[1] == 0);
  PASS("fs_save_delete");
}
