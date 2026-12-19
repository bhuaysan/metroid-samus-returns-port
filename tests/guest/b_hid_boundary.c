// frames: 10
#include "hid_test.h"
#include "transfer_test.h"

// With --boundary and no --input-script, HID's PAD and touch sections are written at the idle
// of every VBlank pair from the input block the app wrote (runtime/shared/boundary.h, "Input").
// tests/guest/run.sh runs this program under tests/boundary/t_input, which creates the boundary
// file, writes one sample into its input block and reads the frames (b_ programs are run only
// there):
//   sample A, pad 0x009 (A, START), touched at (123, 201): the PAD section holds 0x009 (pressed
//     in the first update), the touch section's entry at the index holds X 123, Y 201 and the
//     byte 1 at +4;
//   sample B, pad 0x0A0 (LEFT, DOWN), not touched: the touch section is written (its tick and
//     index move as the PAD's do) and its entry is all zero;
//   sample A again with --input-script giving SELECT+START (0x00C) from frame 1: the script wins:
//     the PAD holds 0x00C and the touch section stays all zero.
//   sample C, pad 0x002 (B), circle pad (-100, 120), not touched: each entry's +0xC holds the
//     pad (X -100, Y 120), its PAD state 0x002 with bits 29 (X <= -41) and 30 (Y >= 41) (HID
//     Shared Memory, "PAD State"), +0x1C the buttons only;
//   sample D, pad 0x001 (A) written and then pad 0 (released) before the guest's first read, a
//     press shorter than a frame: frame 1's entry holds A pressed, frame 2's A released, the later
//     ones nothing (the latch, runtime/shared/boundary.h).
// The program tells the runs apart by the PAD state it reads at frame 1.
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
  uint32_t pad = 0;
  for (uint32_t k = 1; k <= 9; ++k) {
    CHECK(vb_wait(pad_done) == 0);                    // every thread waits: frame k
    const uint32_t index = (k - 1) & 7;
    const uint64_t now = shared[0] | (uint64_t)shared[1] << 32;
    CHECK(now > before);
    CHECK(shared[2] == (uint32_t)before && shared[3] == (uint32_t)(before >> 32));
    CHECK(shared[0x10 / 4] == index);
    if (k == 1) pad = shared[0x1C / 4];
    CHECK(pad == 0x009 || pad == 0x0A0 || pad == 0x00C || pad == 0x002 || pad == 0x001);
    const uint32_t held = pad == 0x001 && k > 1 ? 0 : pad;   // sample D: A for one frame only
    CHECK(shared[0x1C / 4] == held && shared[0x20 / 4] == 0);
    const volatile uint32_t* entry = shared + (0x28 + 0x10 * index) / 4;
    if (pad == 0x002) {                               // sample C: the circle pad
      CHECK(entry[0] == (0x002u | 1u << 29 | 1u << 30));
      CHECK(entry[1] == (k == 1 ? (0x002u | 1u << 29 | 1u << 30) : 0));
      CHECK(entry[2] == 0 && entry[3] == ((uint32_t)(-100 & 0xFFFF) | 120u << 16));
    } else {
      CHECK(entry[0] == held);
      CHECK(entry[1] == (k == 1 ? pad : 0));          // pressed in the first update only
      CHECK(entry[2] == (pad == 0x001 && k == 2 ? 0x001u : 0));   // sample D: released at 2
      CHECK(entry[3] == 0);
    }
    const volatile uint32_t* item = touch + (0x20 + 8 * index) / 4;
    if (pad == 0x00C) {                               // the script's run: no touch written
      for (uint32_t i = 0; i < 0x60 / 4; ++i) CHECK(touch[i] == 0);
    } else {
      CHECK(touch[0] == shared[0] && touch[1] == shared[1]);   // the same update's tick
      CHECK(touch[2] == (uint32_t)before && touch[3] == (uint32_t)(before >> 32));
      CHECK(touch[0x10 / 4] == index);
      CHECK(touch[0x18 / 4] == 0 && touch[0x1C / 4] == 0);     // the raw entry, not written
      if (pad == 0x009) {
        CHECK(item[0] == (123u | 201u << 16));        // X 123, Y 201
        CHECK(item[1] == 1);                          // "contains actual data"
      } else {
        CHECK(item[0] == 0 && item[1] == 0);          // not touched: all zero
      }
    }
    before = now;
  }
  PASS("hid_boundary");
  for (;;) vb_wait(pad_done);                         // frame 10, then END
}
