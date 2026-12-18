// frames: 10
#include "hid_test.h"
#include "transfer_test.h"

// EnableGyroscopeLow drops what was carried (runtime/hle/ipc_hid.cpp, gyro_frame), so a part of a
// turn made before a DisableGyroscopeLow never lands after the next Enable.
// f_hid_gyro_reenable.input turns the yaw by 0.03 degree a frame (1966 x 2^-16), below the
// smallest value the modelled selection gives the game (5 steps, 0.05 degree; ASSUMPTION in
// ipc_hid.cpp): frame 1 carries 0.03, frame 2 writes 6 (0.06), frame 3 carries 0.03 again;
// disabled after frame 3, enabled after frame 6. Frame 7 must start from nothing (0.03: no value)
// and frame 8 write 6; a carry kept over the Disable would write 6 at frame 7.
static void send(uint32_t hid, uint32_t command) {
  t_cmd()[0] = command;
  CHECK(hid_send(hid) == 0);
  CHECK(t_cmd()[1] == 0);
}

void test_main(void) {
  vb_setup(&vb_relay, 0, 1);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  const uint32_t hid = hid_session();
  CHECK(hid_ipc_handles(hid) == 0);
  CHECK(hid_map(t_cmd()[3], 1) == 0);
  send(hid, 0x00130000u);                             // EnableGyroscopeLow, before frame 1
  const volatile uint8_t* g = (const volatile uint8_t*)0x10002000u + 0x158;
  static const int32_t want[10] = {0, 0, 6, 0, -1, -1, -1, 0, 6, 0};   // -1: disabled
  for (uint32_t k = 1; k <= 9; ++k) {
    CHECK(vb_wait(vb_done) == 0);
    if (want[k] >= 0) {
      // the value entry is the one before the last (a 0 entry); with no value both are 0
      const uint32_t index = *(const volatile uint32_t*)(g + 0x10);
      const volatile int16_t* v = (const volatile int16_t*)(g + 0x20 + 6 * ((index + 31) % 32));
      CHECK(v[0] == 0 && v[1] == want[k] && v[2] == 0);
    }
    if (k == 3) send(hid, 0x00140000u);               // DisableGyroscopeLow
    if (k == 6) send(hid, 0x00130000u);               // EnableGyroscopeLow again
  }
  PASS("hid_gyro_reenable");
  for (;;) vb_wait(vb_done);
}
