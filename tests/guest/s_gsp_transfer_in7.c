// expect-stop: DisplayTransfer 64x16 to 64x16 flags 0x00002700
#include "transfer_test.h"
void test_main(void) {   // input format 7 does not exist (0-4); output RGB565 would pair with it
  dt_setup(1);
  dt_one(DT_VRAM, DT_LINEAR, DT_DIM(64, 16), DT_DIM(64, 16), 0x2700);
  PASS("s_gsp_transfer_in7");   // reaching this line is the failure
}
