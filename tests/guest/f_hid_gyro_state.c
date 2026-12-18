// frames: 14
#include "hid_test.h"
#include "transfer_test.h"

// The gyroscope ring at each frame, for later savestate work. Turns of 3.05 and 1.53 value steps a
// frame (f_hid_gyro_state.input) are written only once the carry holds 5 steps, so the values at
// each frame depend on the carry, the index on the update count and the held turn on the script's
// line. Each frame main prints "debug: gyro <index> <h>" (hex), h the FNV-1a hash of the ring's
// 32 entries; a savestate that lost any of them prints other lines.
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
  CHECK(hid_map(t_cmd()[3], 1) == 0);
  t_cmd()[0] = 0x00130000u;                           // EnableGyroscopeLow, before frame 1
  CHECK(hid_send(hid) == 0);
  const volatile uint8_t* g = (const volatile uint8_t*)0x10002000u + 0x158;
  static char line[64] = "gyro ";
  for (uint32_t k = 1; k <= 13; ++k) {
    CHECK(vb_wait(vb_done) == 0);
    const uint32_t index = *(const volatile uint32_t*)(g + 0x10);
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i < 6 * 32; ++i) h = (h ^ g[0x20 + i]) * 16777619u;
    char* p = hex(line + 5, index);
    *p++ = ' ';
    p = hex(p, h);
    *p = 0;
    t_print(line);
  }
  PASS("hid_gyro_state");
  for (;;) vb_wait(vb_done);
}
