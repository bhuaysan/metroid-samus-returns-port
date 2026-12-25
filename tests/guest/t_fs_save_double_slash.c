#include "save_test.h"

// OpenFile takes an empty first component: "//<dir>/<name>" is "/<dir>/<name>", as the game
// sends it once a save exists (#304). A file made and written through the one-slash path reads
// back through the two-slash path, and the other way round, one directory below the root and at
// the root. run.sh's s_fs_*_double_slash and s_fs_save_open_*_empty programs name the empty
// components that stay stops.
static uint8_t one[64], two[64];
static uint8_t back[8];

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
// Write 4 bytes through `from`, read them back through `to`.
static void across(uint32_t fs, uint32_t archive, const char* from, const char* to,
                   const uint8_t* data) {
  const uint32_t from_bytes = sv_utf16(one, 0, from), to_bytes = sv_utf16(two, 0, to);
  uint32_t* cmd = t_cmd();
  uint32_t file = sv_open(fs, archive, 6, one, from_bytes);
  cmd[0] = 0x08030102u; cmd[1] = 0; cmd[2] = 0; cmd[3] = 4; cmd[4] = 0x101;
  cmd[5] = (4u << 4) | 0xA; cmd[6] = (uint32_t)data;
  sv_send(file);
  CHECK(cmd[0] == 0x08030080u && cmd[1] == 0 && cmd[2] == 4);
  sv_close(file);
  file = sv_open(fs, archive, 1, two, to_bytes);
  for (uint32_t i = 0; i < 8; ++i) back[i] = 0xA5;
  cmd[0] = 0x080200C2u; cmd[1] = 0; cmd[2] = 0; cmd[3] = 4; cmd[4] = (4u << 4) | 0xC;
  cmd[5] = (uint32_t)back;
  sv_send(file);
  CHECK(cmd[0] == 0x08020080u && cmd[1] == 0 && cmd[2] == 4);
  for (uint32_t i = 0; i < 4; ++i) CHECK(back[i] == data[i]);
  CHECK(back[4] == 0xA5);
  sv_close(file);
}

void test_main(void) {
  static const uint8_t a[4] = {1, 2, 3, 4}, b[4] = {5, 6, 7, 8}, c[4] = {9, 10, 11, 12},
                       d[4] = {13, 14, 15, 16};
  static uint8_t dir[32];
  const uint32_t fs = sv_session();
  const uint32_t archive = sv_save_archive(fs);
  sv_create_dir(fs, archive, 0, 4, dir, sv_utf16(dir, 0, "/sub/"));
  CHECK(t_cmd()[1] == 0);
  across(fs, archive, "/sub/a.bin", "//sub/a.bin", a);
  across(fs, archive, "//sub/b.bin", "/sub/b.bin", b);
  across(fs, archive, "/c.bin", "//c.bin", c);
  across(fs, archive, "//d.bin", "/d.bin", d);
  PASS("fs_save_double_slash");
}
