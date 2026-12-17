#include "fs_test.h"

// fs:USER OpenFileDirectly opens the RomFS level-3 image (3dbrew "Filesystem services",
// https://www.3dbrew.org/wiki/Filesystem_services: archive 0x3 SelfNCCH, an empty archive path,
// a 0xC-byte binary file path of zeros, read), as the game sends it, and replies with the words
// of 3dbrew "FS:OpenFileDirectly" (https://www.3dbrew.org/wiki/FS:OpenFileDirectly). run-one.sh passes
// --romfs; without it the same program must stop at the open.
static const uint32_t zeros[3] = {0, 0, 0};
static const uint8_t empty[1] = {0};

static uint32_t open_romfs(uint32_t fs) {
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x08030204u;                               // OpenFileDirectly
  cmd[1] = 0;                                         // transaction
  cmd[2] = 3;                                         // archive 0x3, SelfNCCH
  cmd[3] = 1;                                         // archive path EMPTY, 1 byte
  cmd[4] = 1;
  cmd[5] = 2;                                         // file path BINARY, 12 bytes
  cmd[6] = 12;
  cmd[7] = 1;                                         // open flags: read
  cmd[8] = 0;                                         // attributes
  cmd[9] = (1u << 14) | 0x802;
  cmd[10] = (uint32_t)empty;
  cmd[11] = (12u << 14) | 2;
  cmd[12] = (uint32_t)zeros;
  fs_send(fs);
  CHECK(cmd[0] == 0x08030042u);                       // command 0x803, 1 normal, 2 translate
  CHECK(cmd[1] == 0);                                 // result
  CHECK(cmd[2] == 0x10u);                             // one handle, moved
  CHECK(cmd[3] != 0 && cmd[3] != fs);
  return cmd[3];
}

void test_main(void) {
  const uint32_t fs = fs_session();
  const uint32_t file = open_romfs(fs);
  struct Regs h = {{file, 0, 0, 0, 0, 0}};
  svc_call(0x23, &h);                                 // CloseHandle, as the game does
  CHECK(h.r[0] == 0);
  const uint32_t again = open_romfs(fs);              // the game opens it a second time
  CHECK(again != file);
  PASS("fs_open");
}
