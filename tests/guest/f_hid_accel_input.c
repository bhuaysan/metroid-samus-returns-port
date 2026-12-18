// frames: 13
#include "hid_test.h"
#include "transfer_test.h"

// With --input-script (tests/guest/f_hid_accel_input.input) and the accelerometer enabled, every
// frame's HID update signals all three events, the PAD's two and the accelerometer's
// ("HID:GetIPCHandles", words 4-6), and writes the accelerometer section at +0x108 with the same
// tick as the PAD section (one HID update per VBlank pair). Twelve updates: the accelerometer's
// index runs 0 to 7 and then 0 again (3dbrew "HID Shared Memory": eight entries of 6 bytes at
// +0x20; an index of 8 would point at the gyroscope's section).
static uint32_t ev[3], done;
static uint64_t stack[256];

static void reader(uint32_t arg) {                    // waits for the three HID events
  (void)arg;
  for (;;) {
    vb_wait(ev[0]);
    vb_wait(ev[1]);
    vb_wait(ev[2]);                                   // the accelerometer's event
    struct Regs s = {{done, 0, 0, 0, 0, 0}};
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
  ev[0] = t_cmd()[4], ev[1] = t_cmd()[5], ev[2] = t_cmd()[6];
  CHECK(hid_map(block, 1) == 0);
  t_cmd()[0] = 0x00110000u;                           // EnableAccelerometer, before frame 1
  CHECK(hid_send(hid) == 0);
  CHECK(t_cmd()[0] == 0x00110040u && t_cmd()[1] == 0);
  const volatile uint32_t* shared = (const volatile uint32_t*)0x10002000u;
  const volatile uint32_t* accel = shared + 0x108 / 4;
  done = gsp_new_event();
  struct Regs t = {{0x18, (uint32_t)reader, 0, (uint32_t)(stack + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &t);
  CHECK(t.r[0] == 0);
  uint64_t before = 0;
  for (uint32_t k = 1; k <= 12; ++k) {
    CHECK(vb_wait(done) == 0);                        // all three events came: frame k
    const uint32_t index = (k - 1) & 7;
    CHECK(shared[0x10 / 4] == index);                 // the PAD's index
    CHECK(shared[0x1C / 4] == (k >= 2 && k < 5 ? 1u : 0u));   // the script's A
    const uint64_t now = accel[0] | (uint64_t)accel[1] << 32;
    CHECK(now > before);
    CHECK(accel[0] == shared[0] && accel[1] == shared[1]);   // the same update as the PAD's
    CHECK(accel[2] == (uint32_t)before && accel[3] == (uint32_t)(before >> 32));
    CHECK(accel[0x10 / 4] == index);                  // 0..7, then 0 again
    for (int i = 0x20 / 4; i < 0x50 / 4; ++i) CHECK(accel[i] == 0);   // X, Y, Z: no sensor
    for (int i = 0x158 / 4; i < 0x400; ++i) CHECK(shared[i] == 0);    // gyroscope and after
    before = now;
  }
  PASS("hid_accel_input");
  for (;;) vb_wait(done);                             // frame 13, then END
}
