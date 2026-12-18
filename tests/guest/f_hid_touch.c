// frames: 10
#include "hid_test.h"
#include "transfer_test.h"

// With --input-script lines that carry "TOUCH <x> <y>" (tests/guest/f_hid_touch.input), the touch
// section at HID shared memory +0xA8 is written every frame: the tick of the update and the one
// before (the PAD section's), the index (the PAD's), the raw entry left 0, and at the index the
// entry X (u16), Y (u16), the byte 1 while touched, all zero while not (3dbrew "HID Shared
// Memory"). The PAD section is unchanged by it (buttons and the circle pad as before). Same
// reader thread as f_hid_cpad.c. The script's lines: from frame 2 touched at (123, 201), from 3
// at the bottom screen's last pixel (319, 239) with A, from 5 not touched, from 6 at (0, 0) with
// B and the circle pad right, from 8 not touched.
#define XY(x, y) (((uint32_t)(x) & 0xFFFFu) | (uint32_t)(y) << 16)
static const uint32_t buttons[10] = {0, 0, 0, 0x1, 0x1, 0, 0x2, 0x2, 0, 0};
static const uint32_t cpad[10] = {0, 0, 0, 0, 0, 0, XY(100, 0), XY(100, 0), 0, 0};
static const uint32_t touched[10] = {0, 0, 1, 1, 1, 0, 1, 1, 0, 0};
static const uint32_t at[10] = {0, 0, XY(123, 201), XY(319, 239), XY(319, 239), 0, 0, 0, 0, 0};
static uint32_t pad_event[2], pad_done;
static uint64_t pad_stack[256];

static void pad_thread(uint32_t arg) {
  (void)arg;
  for (;;) {
    vb_wait(pad_event[0]);
    vb_wait(pad_event[1]);
    struct Regs s = {{pad_done, 0, 0, 0, 0, 0}};
    svc_call(0x18, &s);                               // SignalEvent: main runs
  }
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
  const volatile uint32_t* touch = shared + 0xA8 / 4;
  pad_done = gsp_new_event();
  struct Regs t = {{0x18, (uint32_t)pad_thread, 0, (uint32_t)(pad_stack + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &t);                                 // CreateThread, priority 0x18
  CHECK(t.r[0] == 0);
  CHECK(shared[0] == 0 && touch[0] == 0);             // nothing before the first frame
  uint64_t before = 0;
  for (uint32_t k = 1; k <= 9; ++k) {
    CHECK(vb_wait(pad_done) == 0);                    // every thread waits: frame k
    const uint32_t index = (k - 1) & 7;
    const uint64_t now = shared[0] | (uint64_t)shared[1] << 32;
    CHECK(now > before);
    CHECK(shared[0x10 / 4] == index);
    CHECK(shared[0x1C / 4] == buttons[k]);
    const volatile uint32_t* entry = shared + (0x28 + 0x10 * index) / 4;
    CHECK((entry[0] & 0xFFFu) == buttons[k] && entry[3] == cpad[k]);
    CHECK(touch[0] == shared[0] && touch[1] == shared[1]);     // the same update's tick
    CHECK(touch[2] == (uint32_t)before && touch[3] == (uint32_t)(before >> 32));
    CHECK(touch[0x10 / 4] == index);
    CHECK(touch[0x18 / 4] == 0 && touch[0x1C / 4] == 0);       // the raw entry, not written
    const volatile uint32_t* item = touch + (0x20 + 8 * index) / 4;
    CHECK(item[0] == at[k] && item[1] == touched[k]);          // X, Y; "contains actual data"
    before = now;
  }
  PASS("hid_touch");
  for (;;) vb_wait(pad_done);                         // frame 10, then END
}
