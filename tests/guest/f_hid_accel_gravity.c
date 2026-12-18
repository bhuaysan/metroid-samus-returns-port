// frames: 12
#include "hid_test.h"
#include "transfer_test.h"

// With --input-script (tests/guest/f_hid_accel_gravity.input), " GRAV <x> <y> <z>" in the
// boundary's frame and units (runtime/shared/boundary.h, "Motion"), HID writes one accelerometer
// entry at every frame's update whether or not the game enabled the accelerometer, in the game's
// axes modelled in runtime/hle/ipc_hid.cpp (word 0 = +x, word 1 = -z, word 2 = -y; the axis
// mapping is an ASSUMPTION there), and signals the accelerometer's event only while enabled. A
// line without GRAV is no gravity: the section is then written only while enabled, with zeros.
// HID Shared Memory, offset 0x108 (3dbrew "HID Shared Memory"): +0 the tick of this update, +8
// the one before, +0x10 the index of the entry written last, the entries of three s16 at +0x20.
static uint32_t accel_event;

static uint32_t accel_signalled(void) {               // WaitSynchronizationN, timeout 0
  uint32_t h = accel_event;
  struct Regs w = {{0, (uint32_t)&h, 1, 0, 0, 0}};
  svc_call(0x25, &w);
  return w.r[0] == 0;                                 // 0x09401BFE: the event is clear
}

static void entry_is(const volatile uint32_t* accel, uint32_t index, int16_t x, int16_t y, int16_t z) {
  const volatile int16_t* e = (const volatile int16_t*)((const volatile uint8_t*)accel + 0x20 + 6 * index);
  CHECK(e[0] == x && e[1] == y && e[2] == z);
}

void test_main(void) {
  vb_setup(&vb_relay, 0, 1);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  const uint32_t hid = hid_session();
  CHECK(hid_ipc_handles(hid) == 0);
  accel_event = t_cmd()[6];
  CHECK(hid_map(t_cmd()[3], 1) == 0);
  const volatile uint32_t* shared = (const volatile uint32_t*)0x10002000u;
  const volatile uint32_t* accel = shared + 0x108 / 4;
  uint64_t before = 0;
  for (uint32_t k = 0; k < 4; ++k) {                  // frames 1 to 4: GRAV 100 -200 300, not enabled
    CHECK(vb_wait(vb_done) == 0);
    const uint64_t now = accel[0] | (uint64_t)accel[1] << 32;
    CHECK(now > before);
    CHECK(accel[2] == (uint32_t)before && accel[3] == (uint32_t)(before >> 32));
    CHECK(accel[0x10 / 4] == k);
    entry_is(accel, k, 100, -300, 200);
    CHECK(!accel_signalled());                        // not enabled: no event
    before = now;
  }
  for (uint32_t k = 0; k < 2; ++k) {                  // frames 5 and 6: no GRAV, not enabled
    CHECK(vb_wait(vb_done) == 0);
    CHECK(accel[0] == (uint32_t)before && accel[1] == (uint32_t)(before >> 32));
    CHECK(accel[0x10 / 4] == 3);
    CHECK(!accel_signalled());
  }
  t_cmd()[0] = 0x00110000u;                           // EnableAccelerometer
  CHECK(hid_send(hid) == 0);
  CHECK(vb_wait(vb_done) == 0);                       // frame 7: no GRAV, enabled: zeros, signalled
  CHECK(accel[0x10 / 4] == 4);
  entry_is(accel, 4, 0, 0, 0);
  CHECK(accel_signalled());
  for (uint32_t k = 5; k < 10; ++k) {                 // frames 8 to 12: GRAV -32767 32767 1, enabled
    CHECK(vb_wait(vb_done) == 0);
    CHECK(accel[0x10 / 4] == k % 8);
    entry_is(accel, k % 8, -32767, -1, -32767);
    CHECK(accel_signalled());
  }
  for (int i = 0x158 / 4; i < 0x400; ++i) CHECK(shared[i] == 0);   // gyroscope and after
  PASS("hid_accel_gravity");
  for (;;) vb_wait(vb_done);
}
