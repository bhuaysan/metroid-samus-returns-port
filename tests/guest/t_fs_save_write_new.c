#include "save_test.h"

// A new SaveData file opened Write|Create (6): FSFile:SetPriority with priority 8 answers result
// 0 and changes no word past it; FSFile:Write with WriteOption 0x10001 (Flush plus reserved
// byte 2, 3dbrew "Filesystem services", WriteOption) writes 4 bytes at offset 0 into the empty
// file and answers 4. The archive commits, a read-only open reads the 4 bytes back, and
// run.sh checks the host file is exactly those 4 bytes.
void test_main(void) {
  static uint8_t data[4] = {1, 2, 3, 0x44};
  static uint8_t buf[4];
  static uint8_t path[32];
  static volatile uint8_t in = 0xA5, out = 0xA5;
  const uint32_t fs = sv_session();
  uint32_t archive = sv_save_archive(fs);
  const uint32_t bytes = sv_utf16(path, 0, "/new.bin");
  sv_open_file(fs, archive, 6, 4, path, bytes);
  uint32_t* cmd = t_cmd();
  CHECK(cmd[0] == 0x08020042u && cmd[1] == 0 && cmd[2] == 0x10u && cmd[3] != 0);
  const uint32_t file = cmd[3];

  cmd[0] = 0x080A0040u; cmd[1] = 8; cmd[2] = 0xA5A55A5Au;   // SetPriority
  sv_send(file);
  CHECK(cmd[0] == 0x080A0040u && cmd[1] == 0 && cmd[2] == 0xA5A55A5Au);

  cmd[0] = 0x08030102u; cmd[1] = 0; cmd[2] = 0; cmd[3] = 4;
  cmd[4] = 0x10001u; cmd[5] = (4u << 4) | 0xAu; cmd[6] = (uint32_t)data;
  sv_send(file);
  CHECK(cmd[0] == 0x08030080u && cmd[1] == 0 && cmd[2] == 4);

  cmd[0] = 0x08080000u;                              // Close
  sv_send(file);
  CHECK(cmd[0] == 0x08080040u && cmd[1] == 0);
  struct Regs fh = {{file, 0, 0, 0, 0, 0}};
  svc_call(0x23, &fh);                               // CloseHandle
  CHECK(fh.r[0] == 0);

  cmd[0] = 0x080D0144u; cmd[1] = archive; cmd[2] = 0; cmd[3] = 0; cmd[4] = 1; cmd[5] = 1;
  cmd[6] = 0x1A; cmd[7] = (uint32_t)&in; cmd[8] = 0x1C; cmd[9] = (uint32_t)&out;
  sv_send(fs);                                       // ControlArchive: commit
  CHECK(cmd[0] == 0x080D0040u && cmd[1] == 0 && in == 0xA5 && out == 0xA5);
  sv_close_archive(fs, archive);
  CHECK(cmd[0] == 0x080E0040u && cmd[1] == 0);

  archive = sv_save_archive(fs);
  sv_open_file(fs, archive, 1, 4, path, bytes);
  CHECK(cmd[0] == 0x08020042u && cmd[1] == 0 && cmd[2] == 0x10u && cmd[3] != 0);
  const uint32_t back = cmd[3];
  cmd[0] = 0x080200C2u; cmd[1] = 0; cmd[2] = 0; cmd[3] = 4; cmd[4] = (4u << 4) | 0xCu;
  cmd[5] = (uint32_t)buf;
  sv_send(back);
  CHECK(cmd[0] == 0x08020080u && cmd[1] == 0 && cmd[2] == 4);
  for (uint32_t i = 0; i < 4; ++i) CHECK(buf[i] == data[i]);
  cmd[0] = 0x08080000u;                              // Close
  sv_send(back);
  CHECK(cmd[0] == 0x08080040u && cmd[1] == 0);
  struct Regs bh = {{back, 0, 0, 0, 0, 0}};
  svc_call(0x23, &bh);                               // CloseHandle
  CHECK(bh.r[0] == 0);
  sv_close_archive(fs, archive);
  CHECK(cmd[0] == 0x080E0040u && cmd[1] == 0);
  PASS("fs_save_write_new");
}
