// frames: 27
// romfs: tree
// save-file: synthetic save data synthetic save data synthetic save data synthetic save data synthetic save data synthetic save data synthetic save data synthetic save data synthetic save data synthetic save data synthetic save data synthetic save data synthetic save data synthetic save data synthetic save data synthetic save data synthetic save data
#include "hid_test.h"
#include "save_test.h"
#include "transfer_test.h"

// The anchors of --input-script (tests/guest/f_input_anchor.input). After "@ open /anchor.bin"
// the lines count from the frame at which the program asks to open that save file; after
// "@ romfs /dir/three.bin" from the frame at which it reads any byte of that file of the RomFS
// (tests/guest/romfs_tree.py's image). An anchor is watched only once every line before it is
// held. Main wakes once per frame k, checks the PAD state of frame k and then, still in frame k,
// does what acts[k] says:
//   1  opens /anchor.bin: too early, the line "4 none" is not held yet (no anchor)
//   5  opens /anchor.bik: another name (no anchor)
//   6  opens /anchor.bin: anchor 1 at frame 6, so B is held from 8, none from 10
//   8  opens /anchor.bin again: anchor 1 was seen, anchor 2 is a RomFS read (no anchor)
//   9  reads all of /dir/three.bin: too early, "+4 none" (frame 10) is not held yet
//  11  reads all of /one.bin, 12 all of /dir/two.bin, which ends where three.bin begins
//  14  reads the last byte of /dir/three.bin: anchor 2 at frame 14, X from 15, none from 17
// Anchor 3 is "@ romfs /one.bin", watched from 18:
//  18  reads /dir/two.bin, which starts where one.bin ends: no anchor (the range is half open)
//  19  reads zero bytes inside one.bin: no anchor
//  20  reads /read.bin of the save archive (the "save-file" line above) at the offset of one.bin's
//      data: no anchor, only a RomFS read counts
//  22  reads one.bin: anchor 3 at frame 22, B from 24, none from 26
// "/anchor.bik" at frame 5 differs from "/anchor.bin" only in its last character.
// tests/guest/run.sh also checks the "guest: input anchor" lines.
#define OPEN_ANCHOR 1
#define OPEN_OTHER 2
#define READ_ONE 3
#define READ_TWO 4
#define READ_THREE 5
#define READ_THREE_LAST 6
#define READ_ZERO 7
#define READ_SAVE 8
static const uint32_t pad[27] = {0, 0, 1, 1, 0, 0, 0, 0, 2, 2, 0, 0, 0, 0, 0, 0x400, 0x400, 0, 0,
                                 0, 0, 0, 0, 0, 2, 2, 0};
static const uint8_t acts[27] = {0, OPEN_ANCHOR, 0, 0, 0, OPEN_OTHER, OPEN_ANCHOR, 0, OPEN_ANCHOR,
                                 READ_THREE, 0, READ_ONE, READ_TWO, 0, READ_THREE_LAST, 0, 0, 0,
                                 READ_TWO, READ_ZERO, READ_SAVE, 0, READ_ONE};
static uint32_t pad_event[2], pad_done;
static uint64_t pad_stack[256];
static uint8_t buf[0x100];
static const uint32_t zeros[3] = {0, 0, 0};
static const uint8_t empty[1] = {0};

static void pad_thread(uint32_t arg) {
  (void)arg;
  for (;;) {
    vb_wait(pad_event[0]);
    vb_wait(pad_event[1]);
    struct Regs s = {{pad_done, 0, 0, 0, 0, 0}};
    svc_call(0x18, &s);                               // SignalEvent: main runs
  }
}

static uint32_t open_romfs(uint32_t fs) {             // OpenFileDirectly, as t_fs_romfs.c
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x08030204u; cmd[1] = 0; cmd[2] = 3; cmd[3] = 1; cmd[4] = 1; cmd[5] = 2; cmd[6] = 12;
  cmd[7] = 1; cmd[8] = 0; cmd[9] = (1u << 14) | 0x802; cmd[10] = (uint32_t)empty;
  cmd[11] = (12u << 14) | 2; cmd[12] = (uint32_t)zeros;
  sv_send(fs);
  CHECK(cmd[1] == 0);
  return cmd[3];
}
static void read_romfs(uint32_t file, uint32_t offset, uint32_t size) {   // FSFile Read
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x080200C2u; cmd[1] = offset; cmd[2] = 0; cmd[3] = size; cmd[4] = (size << 4) | 0xC;
  cmd[5] = (uint32_t)buf;
  sv_send(file);
  CHECK(cmd[1] == 0 && cmd[2] == size);
}
static void read_save(uint32_t fs, uint32_t archive, uint32_t offset) {   // one byte of /read.bin
  static uint8_t path[0x40];
  const uint32_t bytes = sv_utf16(path, 0, "/read.bin");
  sv_open_file(fs, archive, 1, 4, path, bytes);
  uint32_t* cmd = t_cmd();
  CHECK(cmd[1] == 0);
  const uint32_t file = cmd[3];
  cmd[0] = 0x080200C2u; cmd[1] = offset; cmd[2] = 0; cmd[3] = 1; cmd[4] = (1u << 4) | 0xC;
  cmd[5] = (uint32_t)buf;
  sv_send(file);
  CHECK(cmd[1] == 0 && cmd[2] == 1);
}
static void open_save(uint32_t fs, uint32_t archive, const char* name) {
  static uint8_t path[0x40];
  const uint32_t bytes = sv_utf16(path, 0, name);
  sv_open_file(fs, archive, 1, 4, path, bytes);       // Read: the file does not exist
  CHECK(t_cmd()[1] == 0xC8804478u);
}

void test_main(void) {
  vb_setup(&vb_relay, 0, 1);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  const uint32_t hid = hid_session();
  CHECK(hid_ipc_handles(hid) == 0);
  const uint32_t block = t_cmd()[3];
  pad_event[0] = t_cmd()[4];
  pad_event[1] = t_cmd()[5];
  CHECK(hid_map(block, 1) == 0);
  const volatile uint32_t* shared = (const volatile uint32_t*)0x10002000u;
  const uint32_t fs = sv_session();
  const uint32_t archive = sv_save_archive(fs);
  const uint32_t romfs = open_romfs(fs);
  // romfs_tree.py: the file data starts at the header's word 9; one.bin, two.bin, three.bin
  // lie at +0x000, +0x100, +0x180 of it.
  read_romfs(romfs, 0, 0x28);
  uint32_t data;
  __builtin_memcpy(&data, buf + 0x24, 4);
  pad_done = gsp_new_event();
  struct Regs t = {{0x18, (uint32_t)pad_thread, 0, (uint32_t)(pad_stack + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &t);                                 // CreateThread, priority 0x18
  CHECK(t.r[0] == 0);
  for (uint32_t k = 1; k <= 26; ++k) {
    CHECK(vb_wait(pad_done) == 0);                    // every thread waits: frame k
    CHECK(shared[0x1C / 4] == pad[k]);
    switch (k < sizeof acts ? acts[k] : 0) {
      case OPEN_ANCHOR: open_save(fs, archive, "/anchor.bin"); break;
      case OPEN_OTHER: open_save(fs, archive, "/anchor.bik"); break;
      case READ_ONE: read_romfs(romfs, data, 0x100); break;
      case READ_TWO: read_romfs(romfs, data + 0x100, 0x80); break;
      case READ_THREE: read_romfs(romfs, data + 0x180, 0x80); break;
      case READ_ZERO: read_romfs(romfs, data + 0x10, 0); break;
      case READ_SAVE: read_save(fs, archive, data); break;
      case READ_THREE_LAST: read_romfs(romfs, data + 0x1FF, 1); break;
      default: break;
    }
  }
  PASS("input_anchor");
  for (;;) vb_wait(pad_done);                         // frame 27, then END
}
