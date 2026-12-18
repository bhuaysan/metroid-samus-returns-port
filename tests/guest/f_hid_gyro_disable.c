// frames: 12
#include "hid_test.h"
#include "transfer_test.h"

// The gyroscope's turns made while it is disabled are dropped (runtime/hle/ipc_hid.cpp,
// gyro_frame and EnableGyroscopeLow): a later Enable gives the game no turn made while disabled.
// f_hid_gyro_disable.input turns the yaw by 5 degrees a frame (500 value steps of 0.01 degree,
// ring word 1 in the axes modelled in ipc_hid.cpp, an ASSUMPTION there) from frame 1 on. Enabled
// before frame 1, disabled after frame 3, enabled again after frame 6: every value entry written
// is 500 on word 1 and 0 on the others, followed by a 0 entry; while disabled the index stays. A
// writer that kept the disabled frames' turn in its carry would write 2000 at frame 7.
static void enable(uint32_t hid, uint32_t command) {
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
  enable(hid, 0x00130000u);                           // EnableGyroscopeLow, before frame 1
  const volatile uint8_t* g = (const volatile uint8_t*)0x10002000u + 0x158;
  uint32_t updates = 0;
  for (uint32_t k = 1; k <= 11; ++k) {
    CHECK(vb_wait(vb_done) == 0);
    const uint32_t index = *(const volatile uint32_t*)(g + 0x10);
    if (k >= 4 && k <= 6) {
      CHECK(index == 5);                              // disabled: frame 3's index stays
    } else {
      ++updates;
      CHECK(index == (2 * updates - 1) % 32);
      const volatile int16_t* v = (const volatile int16_t*)(g + 0x20 + 6 * ((index + 31) % 32));
      const volatile int16_t* z = (const volatile int16_t*)(g + 0x20 + 6 * index);
      CHECK(v[0] == 0 && v[1] == 500 && v[2] == 0);   // this frame's turn, nothing from before
      CHECK(z[0] == 0 && z[1] == 0 && z[2] == 0);
    }
    if (k == 3) enable(hid, 0x00140000u);             // DisableGyroscopeLow
    if (k == 6) enable(hid, 0x00130000u);             // EnableGyroscopeLow again
  }
  CHECK(updates == 8);
  PASS("hid_gyro_disable");
  for (;;) vb_wait(vb_done);
}
