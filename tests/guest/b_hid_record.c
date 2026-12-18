// frames: 40
#include "hid_test.h"
#include "save_test.h"
#include "transfer_test.h"

// What --record-input writes replays to the same HID bytes. Under tests/boundary/t_input live
// (the app's side, which writes input samples while the guest runs, at frames of its own
// reading) the guest runs this program with --boundary and --record-input; tests/guest/run.sh
// then runs it again with that record as --input-script and no boundary. At every frame k (1 to
// 39) main prints "debug: hid_record <k> <h>", h the FNV-1a hash of the 0x238 bytes of HID's
// shared memory from +0 (the PAD section, its ticks, index and entries) through the touch,
// accelerometer and gyroscope sections (+0x158 to +0x238, its ring of the turns taken);
// EnableGyroscopeLow is sent before frame 1. Both runs must print the same lines. Main opens the
// save file /rec.bin (which does not exist) twice at frame 6 and once at frame 30, three
// OpenFiles the record keeps as anchors ("@ open /rec.bin"), two of them in one frame; run.sh
// writes its last sample once the app read frame 31, so that the line comes after the third
// (frame 30's idle publishes frame 30 and takes its input; a sample written on reading frame 30
// could still be taken before main's open of frame 30, and the record would then leave that
// anchor out).
static uint32_t pad_event[2], pad_done;
static uint64_t pad_stack[256];

static void pad_thread(uint32_t arg) {
  (void)arg;
  for (;;) {
    vb_wait(pad_event[0]);                            // ONESHOT: the wait clears it
    vb_wait(pad_event[1]);                            // the touch event, signalled too
    struct Regs s = {{pad_done, 0, 0, 0, 0, 0}};
    svc_call(0x18, &s);                               // SignalEvent: main runs
  }
}

static void open_save(uint32_t fs, uint32_t archive) {
  static uint8_t path[0x40];
  const uint32_t bytes = sv_utf16(path, 0, "/rec.bin");
  sv_open_file(fs, archive, 1, 4, path, bytes);       // Read: the file does not exist
  CHECK(t_cmd()[1] == 0xC8804478u);
}

static char* hex(char* p, uint32_t v) {
  for (int s = 28; s >= 0; s -= 4) *p++ = "0123456789abcdef"[(v >> s) & 15];
  return p;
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
  t_cmd()[0] = 0x00130000u;                           // EnableGyroscopeLow, before frame 1
  CHECK(hid_send(hid) == 0);
  const volatile uint8_t* shared = (const volatile uint8_t*)0x10002000u;
  const uint32_t fs = sv_session();
  const uint32_t archive = sv_save_archive(fs);
  pad_done = gsp_new_event();
  struct Regs t = {{0x18, (uint32_t)pad_thread, 0, (uint32_t)(pad_stack + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &t);                                 // CreateThread, priority 0x18
  CHECK(t.r[0] == 0);
  static char line[64] = "hid_record ";
  for (uint32_t k = 1; k <= 39; ++k) {
    CHECK(vb_wait(pad_done) == 0);                    // every thread waits: frame k
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i < 0x238; ++i) h = (h ^ shared[i]) * 16777619u;
    char* p = hex(line + 11, k);
    *p++ = ' ';
    p = hex(p, h);
    *p = 0;
    t_print(line);
    if (k == 6 || k == 30) open_save(fs, archive);
    if (k == 6) open_save(fs, archive);
  }
  PASS("hid_record");
  for (;;) vb_wait(pad_done);                         // frame 40, then END
}
