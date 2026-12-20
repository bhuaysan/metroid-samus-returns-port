// frames: 3
#include "vblank_test.h"
#include "transfer_test.h"

// With --capture (tests/guest/run.sh, capture-check.py --fbload): the top screen's framebuffer
// info flag set before VBlank pair 1 and the bottom one's before pair 2. Each pair records an
// FBLOAD with the flag set, then clears it (runtime/hle/ipc_gsp.cpp, load_framebuffer_info).
#define TOP ((volatile uint8_t*)0x10000200u)
#define BOTTOM ((volatile uint8_t*)0x10000240u)

void test_main(void) {
  vb_setup(&vb_relay, 1, 1);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  for (uint32_t i = 0; i < 0x80; ++i) TOP[i] = (uint8_t)(i * 3 + 1);   // both screens
  TOP[0] = 1; TOP[1] = 1;                             // entry 1, flag set
  BOTTOM[0] = 0; BOTTOM[1] = 0;
  CHECK(vb_wait(vb_done) == 0);                       // pair 1: the top screen is loaded
  CHECK(TOP[1] == 0 && BOTTOM[1] == 0);
  BOTTOM[1] = 1;
  CHECK(vb_wait(vb_done) == 0);                       // pair 2: the bottom screen
  CHECK(TOP[1] == 0 && BOTTOM[1] == 0);
  PASS("capture_fbload");
  for (;;) vb_wait(vb_done);                          // pair 3, then END
}
