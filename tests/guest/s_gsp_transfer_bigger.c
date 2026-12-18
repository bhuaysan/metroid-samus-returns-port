// expect-stop: DisplayTransfer 64x16 to 64x24 flags 0x00001000
#include "transfer_test.h"
void test_main(void) {   // an output taller than the input
  dt_setup(1);
  dt_one(DT_VRAM, DT_LINEAR, DT_DIM(64, 16), DT_DIM(64, 24), 0x1000);
  PASS("s_gsp_transfer_bigger");   // reaching this line is the failure
}
