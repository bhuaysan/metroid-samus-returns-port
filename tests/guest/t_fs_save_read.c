// save-file: guest save data
#include "save_test.h"

// A save file that exists opens read-only: OpenFile answers with a moved file session, Read
// copies the host file's bytes, Close ends it. save_dir.sh writes the first line's text and a
// line break, 16 bytes, into savedata/read.bin.
static const char want[] = "guest save data\n";

void test_main(void) {
  const uint32_t fs = sv_session();
  const uint32_t archive = sv_save_archive(fs);
  static uint8_t path[32];
  const uint32_t bytes = sv_utf16(path, 0, "/read.bin");
  sv_open_file(fs, archive, 1, 4, path, bytes);
  uint32_t* cmd = t_cmd();
  CHECK(cmd[0] == 0x08020042u && cmd[1] == 0 && cmd[2] == 0x10u);
  const uint32_t file = cmd[3];
  CHECK(file != 0 && file != fs);

  static char buf[24];
  for (uint32_t i = 0; i < 24; ++i) buf[i] = 'x';
  cmd[0] = 0x080200C2u; cmd[1] = 0; cmd[2] = 0; cmd[3] = 16; cmd[4] = (16u << 4) | 0xC;
  cmd[5] = (uint32_t)buf;                             // Read 16 bytes at 0
  sv_send(file);
  CHECK(cmd[0] == 0x08020080u && cmd[1] == 0 && cmd[2] == 16);
  uint32_t same = 1;
  for (uint32_t i = 0; i < 16; ++i) same &= buf[i] == want[i];
  CHECK(same && buf[16] == 'x');
  cmd[0] = 0x080200C2u; cmd[1] = 12; cmd[2] = 0; cmd[3] = 4; cmd[4] = (4u << 4) | 0xC;
  cmd[5] = (uint32_t)(buf + 17);                      // the last 4 bytes, unaligned
  sv_send(file);
  CHECK(cmd[1] == 0 && cmd[2] == 4 && buf[16] == 'x' && buf[17] == 'a' && buf[18] == 't');
  CHECK(buf[19] == 'a' && buf[20] == '\n' && buf[21] == 'x');

  cmd[0] = 0x08080000u;                               // Close
  sv_send(file);
  CHECK(cmd[0] == 0x08080040u && cmd[1] == 0);
  struct Regs h = {{file, 0, 0, 0, 0, 0}};
  svc_call(0x23, &h);                                 // CloseHandle
  CHECK(h.r[0] == 0);
  sv_close_archive(fs, archive);
  CHECK(cmd[1] == 0);
  PASS("fs_save_read");
}
