#include "vblank_test.h"

// The pair clock is ceil(k * 268111856 / 60), a fixed grid: service calls inside a frame move
// the virtual clock, but the next pair is still raised on its own grid point, not shifted by
// them (3dbrew "Hardware", https://www.3dbrew.org/wiki/Hardware, the tick rate).
void test_main(void) {
  static const uint64_t grid[5] = {VB_PAIR_1, VB_PAIR_2, VB_PAIR_3, VB_PAIR_4, VB_PAIR_5};
  uint32_t relay = 0;
  vb_setup(&relay, 1, 1);
  for (uint32_t k = 0; k < 5; ++k) {
    CHECK(vb_wait_timeout(relay, 100000000u, 0) == 0);
    CHECK(vb_tick() == grid[k] + 268ull);
    CHECK(vb_int()[1] == 2);
    CHECK(vb_list()[0] == 2 && vb_list()[1] == 3);
    vb_int()[0] = 0;                                  // the reader takes both entries
    vb_int()[1] = 0;
    for (uint32_t i = 0; i < 1000; ++i) vb_tick();    // service calls inside the frame
    vb_clear(relay);
  }
  PASS("clock_frame");
}
