// frames: 3
#include "vblank_test.h"

// The VBlank grid is fixed from tick 0: pair k at ceil(k * 268111856 / 60). Service calls while
// main runs move the clock past pair 1 without raising it; the next idle raises that overdue pair
// at the current clock instead of jumping to pair 2's boundary, and pair 2 then falls on its grid
// (3dbrew "Hardware", https://www.3dbrew.org/wiki/Hardware, the tick rate).
void test_main(void) {
  uint32_t relay = 0;
  vb_setup(&relay, 1, 1);
  for (uint32_t i = 0; i < 20000; ++i) vb_tick();     // past 4468531, short of 8937062
  CHECK(vb_wait_timeout(relay, 100000000u, 0) == 0);
  const uint64_t overdue = vb_tick();
  CHECK(overdue >= VB_PAIR_1 && overdue < VB_PAIR_2);
  CHECK(vb_int()[0] == 0 && vb_int()[1] == 2);
  CHECK(vb_list()[0] == 2 && vb_list()[1] == 3);
  CHECK(vb_wait_timeout(relay, 100000000u, 0) == 0);  // pair 2, on its grid
  CHECK(vb_tick() == VB_PAIR_2 + 268ull);
  CHECK(vb_int()[1] == 4);
  CHECK(vb_list()[2] == 2 && vb_list()[3] == 3);
  PASS("clock_vblank_overdue");
  for (;;) CHECK(vb_wait_timeout(relay, 100000000u, 0) == 0);   // pair 3 ends the run
}
