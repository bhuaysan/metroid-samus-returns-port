// expect-stop: DisplayTransfer 64x8 to 64x8 flags 0x00000000
#include "transfer_test.h"
void test_main(void) {   // a height under 16
  dt_setup(1);
  dt_one(DT_VRAM, DT_LINEAR, DT_DIM(64, 8), DT_DIM(64, 8), 0x0000);
  PASS("s_gsp_transfer_short");   // reaching this line is the failure
}
