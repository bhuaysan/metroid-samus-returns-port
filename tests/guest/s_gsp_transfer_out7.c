// expect-stop: DisplayTransfer 64x16 to 64x16 flags 0x00007000
#include "transfer_test.h"
void test_main(void) {   // output format 7 does not exist (0-4); an RGBA8 input pairs with any
  dt_setup(1);
  dt_one(DT_VRAM, DT_LINEAR, DT_DIM(64, 16), DT_DIM(64, 16), 0x7000);
  PASS("s_gsp_transfer_out7");   // reaching this line is the failure
}
