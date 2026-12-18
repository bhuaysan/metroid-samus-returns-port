// frames: 10
#include "hid_test.h"
#include "transfer_test.h"

// With --input-script lines that carry "CPAD <x> <y>" (tests/guest/f_hid_cpad.input), every PAD
// entry HID writes holds the circle pad at +0xC ("the low s16 is the X coordinate, the high s16
// is the Y coordinate", 3dbrew "HID Shared Memory") and, in its PAD state, bits 28-31 set by the
// page's thresholds (right X >= 41, left X <= -41, up Y >= 41, down Y <= -41); the pressed and
// released words count those bits as they count buttons. The current PAD state at +0x1C holds
// the buttons only ("Bit28-31 only apply to the PAD fields in the array entries"), and the raw
// circle pad at +0x20 stays 0. Same reader thread as f_hid_input.c.
#define XY(x, y) (((uint32_t)(x) & 0xFFFFu) | (uint32_t)(y) << 16)
#define R (1u << 28)
#define L (1u << 29)
#define U (1u << 30)
#define D (1u << 31)
static const uint32_t buttons[10] = {0, 0, 0, 0x1, 0, 0, 0x2, 0x2, 0, 0};
static const uint32_t cpad[10] = {0, 0, XY(0, 156), XY(100, 0), XY(-41, -41), XY(40, -40),
                                  XY(-156, -156), XY(-156, -156), 0, 0};
static const uint32_t bits[10] = {0, 0, U, R, L | D, 0, L | D, L | D, 0, 0};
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
  pad_done = gsp_new_event();
  struct Regs t = {{0x18, (uint32_t)pad_thread, 0, (uint32_t)(pad_stack + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &t);                                 // CreateThread, priority 0x18
  CHECK(t.r[0] == 0);
  for (uint32_t k = 1; k <= 9; ++k) {
    CHECK(vb_wait(pad_done) == 0);                    // every thread waits: frame k
    const uint32_t index = (k - 1) & 7;
    const uint32_t now = buttons[k] | bits[k], before = buttons[k - 1] | bits[k - 1];
    CHECK(shared[0x10 / 4] == index);
    CHECK(shared[0x1C / 4] == buttons[k]);            // no circle-pad bits here
    CHECK(shared[0x20 / 4] == 0);                     // the raw circle pad is not written
    const volatile uint32_t* entry = shared + (0x28 + 0x10 * index) / 4;
    CHECK(entry[0] == now);
    CHECK(entry[1] == (now & ~before));               // pressed, direction bits included
    CHECK(entry[2] == (before & ~now));               // released, direction bits included
    CHECK(entry[3] == cpad[k]);                       // X low, Y high
  }
  PASS("hid_cpad");
  for (;;) vb_wait(pad_done);                         // frame 10, then END
}
