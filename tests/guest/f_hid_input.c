// frames: 10
#include "hid_test.h"
#include "transfer_test.h"

// With --input-script (tests/guest/f_hid_input.input), HID's PAD section is written at the idle
// of every VBlank pair once the block is mapped, and HID's first two events (PAD and touch) are
// signalled (3dbrew "HID Shared Memory"; "HID:GetIPCHandles", words 4-5). A thread like an input
// reader waits for both events and wakes main, which checks the section: the tick (the virtual
// clock at the pair, which rises from frame to frame; its exact value is the clock's, not checked
// here) and the one before, the index (0 to 7, then 0 again), the current state and the entry.
static const uint32_t pad[10] = {0, 0, 0x1, 0x9, 0x9, 0, 0, 0xA80, 0xA80, 0xA80};
static uint32_t pad_event[2], pad_done;
static uint64_t pad_stack[256];

static void pad_thread(uint32_t arg) {
  (void)arg;
  for (;;) {
    vb_wait(pad_event[0]);                            // ONESHOT: the wait clears it
    vb_wait(pad_event[1]);                            // signalled too: returns at once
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
  CHECK(shared[0] == 0 && shared[0x1C / 4] == 0);     // nothing before the first frame
  uint64_t before = 0;                                // the tick of the last update
  for (uint32_t k = 1; k <= 9; ++k) {
    CHECK(vb_wait(pad_done) == 0);                    // every thread waits: frame k
    const uint32_t index = (k - 1) & 7;
    const uint64_t now = shared[0] | (uint64_t)shared[1] << 32;
    CHECK(now > before);                              // this update's tick, after the last
    CHECK(shared[2] == (uint32_t)before && shared[3] == (uint32_t)(before >> 32));
    before = now;
    CHECK(shared[0x10 / 4] == index);
    CHECK(shared[0x18 / 4] == 0 && shared[0x20 / 4] == 0);   // slider, raw circle pad
    CHECK(shared[0x1C / 4] == pad[k]);
    const volatile uint32_t* entry = shared + (0x28 + 0x10 * index) / 4;
    CHECK(entry[0] == pad[k]);
    CHECK(entry[1] == (pad[k] & ~pad[k - 1]));        // pressed since the last update
    CHECK(entry[2] == (pad[k - 1] & ~pad[k]));        // released since the last update
    CHECK(entry[3] == 0);                             // circle pad centred
    CHECK(shared[0xA8 / 4] == 0);                     // the touch section is not written
  }
  PASS("hid_input");
  for (;;) vb_wait(pad_done);                         // frame 10, then END
}
