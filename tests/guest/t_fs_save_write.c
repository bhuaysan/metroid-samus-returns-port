#include "save_test.h"

// The save write path as the game sends it: OpenFile with Write|Create (6) makes the missing
// file, empty; SetSize 0x14DC; Write of all of it, WriteOption 0x101 (Flush, Update Time Stamp);
// Close; ControlArchive action 0 (commit) with one-byte input and output buffers, which are
// neither read nor written; CloseArchive. Then the file reads back through a new archive and a
// read-only open, and a second Write|Create open keeps it as it is. run.sh checks the host file
// savedata/new.bin afterwards: 0x14DC bytes, byte i is (i * 7 + 3) & 0xFF, except bytes
// 0x14D8-0x14DB, which are bytes 1-4 of that pattern.
static uint8_t data[0x14E0], back[0x14E0];

static void sv_rw(uint32_t file, uint32_t command, uint32_t at, uint32_t size, const void* p) {
  uint32_t* cmd = t_cmd();                            // Read (0x080200C2) or Write (0x08030102)
  cmd[0] = command; cmd[1] = at; cmd[2] = 0; cmd[3] = size;
  if (command == 0x08030102u) {
    cmd[4] = 0x101; cmd[5] = (size << 4) | 0xA; cmd[6] = (uint32_t)p;
  } else {
    cmd[4] = (size << 4) | 0xC; cmd[5] = (uint32_t)p;
  }
  sv_send(file);
  CHECK(cmd[0] == (command & 0xFFFF0000u) + 0x80u && cmd[1] == 0 && cmd[2] == size);
}
static uint32_t sv_open(uint32_t fs, uint32_t archive, uint32_t flags, const uint8_t* path,
                        uint32_t bytes) {
  sv_open_file(fs, archive, flags, 4, path, bytes);
  uint32_t* cmd = t_cmd();
  CHECK(cmd[0] == 0x08020042u && cmd[1] == 0 && cmd[2] == 0x10u && cmd[3] != 0);
  return cmd[3];
}
static void sv_close(uint32_t file) {                 // Close, then CloseHandle
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x08080000u;
  sv_send(file);
  CHECK(cmd[0] == 0x08080040u && cmd[1] == 0);
  struct Regs h = {{file, 0, 0, 0, 0, 0}};
  svc_call(0x23, &h);
  CHECK(h.r[0] == 0);
}

void test_main(void) {
  for (uint32_t i = 0; i < sizeof data; ++i) data[i] = (uint8_t)(i * 7 + 3);
  static uint8_t path[32];
  const uint32_t bytes = sv_utf16(path, 0, "/new.bin");
  const uint32_t fs = sv_session();
  uint32_t archive = sv_save_archive(fs);
  uint32_t file = sv_open(fs, archive, 6, path, bytes);   // missing: made, empty
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x08050080u; cmd[1] = 0x14DC; cmd[2] = 0;  // SetSize
  sv_send(file);
  CHECK(cmd[0] == 0x08050040u && cmd[1] == 0);
  sv_rw(file, 0x08030102u, 0, 0x14DC, data);           // Write all of it
  sv_rw(file, 0x08030102u, 0x14D8, 4, data + 1);       // the last 4 bytes, from an odd address
  sv_close(file);
  static volatile uint8_t in = 0xA5, out = 0xA5;
  cmd[0] = 0x080D0144u; cmd[1] = archive; cmd[2] = 0; cmd[3] = 0; cmd[4] = 1; cmd[5] = 1;
  cmd[6] = 0x1A; cmd[7] = (uint32_t)&in; cmd[8] = 0x1C; cmd[9] = (uint32_t)&out;
  sv_send(fs);                                        // ControlArchive: commit
  CHECK(cmd[0] == 0x080D0040u && cmd[1] == 0 && in == 0xA5 && out == 0xA5);
  sv_close_archive(fs, archive);
  CHECK(cmd[1] == 0);

  archive = sv_save_archive(fs);                      // it reads back
  file = sv_open(fs, archive, 1, path, bytes);
  sv_rw(file, 0x080200C2u, 0, 0x14DC, back);
  uint32_t same = 1;
  for (uint32_t i = 0; i < 0x14D8; ++i) same &= back[i] == data[i];
  for (uint32_t i = 0; i < 4; ++i) same &= back[0x14D8 + i] == data[1 + i];
  CHECK(same);
  sv_close(file);
  file = sv_open(fs, archive, 6, path, bytes);        // exists: opened as it is
  sv_close(file);
  file = sv_open(fs, archive, 1, path, bytes);
  back[0] = back[0x14DB] = 0;
  sv_rw(file, 0x080200C2u, 0, 0x14DC, back);
  CHECK(back[0] == data[0] && back[0x14DB] == data[4]);
  sv_close(file);
  sv_close_archive(fs, archive);
  PASS("fs_save_write");
}
