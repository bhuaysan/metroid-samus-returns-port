// expect-stop: DisplayTransfer 56x16 to 56x16 flags 0x00000000
#include "transfer_test.h"
void test_main(void) {   // a width under 64
  dt_setup(1);
  dt_one(DT_VRAM, DT_LINEAR, DT_DIM(56, 16), DT_DIM(56, 16), 0x0000);
  PASS("s_gsp_transfer_narrow");   // reaching this line is the failure
}
