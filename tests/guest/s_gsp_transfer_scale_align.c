// expect-stop: DisplayTransfer 80x16 to 80x16 flags 0x01001000
#include "transfer_test.h"
void test_main(void) {   // RGB8, 2x1: width/2 = 40 is not a multiple of 16
  dt_setup(1);
  dt_one(DT_VRAM, DT_LINEAR, DT_DIM(80, 16), DT_DIM(80, 16), 0x01001000);
  PASS("s_gsp_transfer_scale_align");   // reaching this line is the failure
}
