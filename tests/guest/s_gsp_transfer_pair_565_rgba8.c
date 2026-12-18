// expect-stop: DisplayTransfer 64x16 to 64x16 flags 0x00000200
#include "transfer_test.h"
void test_main(void) {   // RGB565 to RGBA8: "No interrupt"
  dt_setup(1);
  dt_one(DT_VRAM, DT_LINEAR, DT_DIM(64, 16), DT_DIM(64, 16), 0x0200);
  PASS("s_gsp_transfer_pair_565_rgba8");   // reaching this line is the failure
}
