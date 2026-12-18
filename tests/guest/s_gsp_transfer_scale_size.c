// expect-stop: DisplayTransfer 128x16 to 64x16 flags 0x01001004
#include "transfer_test.h"
void test_main(void) {   // a downscale with an output narrower than the input
  dt_setup(1);
  dt_one(DT_VRAM, DT_LINEAR, DT_DIM(128, 16), DT_DIM(64, 16), 0x01001004);
  PASS("s_gsp_transfer_scale_size");   // reaching this line is the failure
}
