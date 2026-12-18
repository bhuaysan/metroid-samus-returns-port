// expect-stop: DisplayTransfer 0x1f000000 to 0x30001800
#include "transfer_test.h"
void test_main(void) {   // an output 0x800 bytes past the committed linear memory
  dt_setup(1);
  dt_one(DT_VRAM, DT_LINEAR + 0x1800, DT_DIM(64, 16), DT_DIM(64, 16), 0x0000);
  PASS("s_gsp_transfer_linear");   // reaching this line is the failure
}
