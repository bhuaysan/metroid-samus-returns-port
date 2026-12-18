// expect-stop: DisplayTransfer 128x16 to 64x16 flags 0x00001000
#include "transfer_test.h"
void test_main(void) {   // a narrower output without bit 2 "crop"
  dt_setup(1);
  dt_one(DT_VRAM, DT_LINEAR, DT_DIM(128, 16), DT_DIM(64, 16), 0x1000);
  PASS("s_gsp_transfer_crop");   // reaching this line is the failure
}
