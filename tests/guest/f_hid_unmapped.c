// frames: 6
#include "hid_test.h"
#include "transfer_test.h"

// No shared block or an unmapped one: a VBlank pair writes nothing and signals no sensor event.
void test_main(void) {
  vb_setup(&vb_relay, 0, 1);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  CHECK(vb_wait(vb_done) == 0);                       // frame 1: no hid:USER session, no block
  const uint32_t hid = hid_session();
  CHECK(hid_ipc_handles(hid) == 0);
  uint32_t h[6];
  for (int i = 0; i < 6; ++i) h[i] = t_cmd()[3 + i];
  t_cmd()[0] = 0x00110000u;                           // EnableAccelerometer
  CHECK(hid_send(hid) == 0);
  t_cmd()[0] = 0x00130000u;                           // EnableGyroscopeLow
  CHECK(hid_send(hid) == 0);
  for (uint32_t k = 0; k < 2; ++k) {                  // frames 2 and 3: block not mapped
    CHECK(vb_wait(vb_done) == 0);
    uint32_t e = h[3];                                // the accelerometer event
    struct Regs w = {{0, (uint32_t)&e, 1, 0, 0, 0}};
    svc_call(0x25, &w);
    CHECK(w.r[0] == 0x09401BFEu);                     // the event is clear
    e = h[4];                                         // the gyroscope event
    w = (struct Regs){{0, (uint32_t)&e, 1, 0, 0, 0}};
    svc_call(0x25, &w);
    CHECK(w.r[0] == 0x09401BFEu);                     // the event is clear
  }
  t_cmd()[0] = 0x00120000u;                           // DisableAccelerometer
  CHECK(hid_send(hid) == 0);
  t_cmd()[0] = 0x00140000u;                           // DisableGyroscopeLow
  CHECK(hid_send(hid) == 0);
  CHECK(hid_map(h[0], 1) == 0);
  const volatile uint32_t* shared = (const volatile uint32_t*)0x10002000u;
  for (uint32_t k = 0; k < 2; ++k) {                  // frames 4 and 5: mapped, still no source
    CHECK(vb_wait(vb_done) == 0);
    for (int i = 0; i < 0x400; ++i) CHECK(shared[i] == 0);
  }
  PASS("hid_unmapped");
  for (;;) vb_wait(vb_done);                          // frame 6, then END
}
