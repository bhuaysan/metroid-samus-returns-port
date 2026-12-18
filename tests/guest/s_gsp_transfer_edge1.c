// expect-stop: DisplayTransfer 0x1f000000 to 0x30001408
#include "transfer_test.h"
void test_main(void) {   // output format 1: the buffer ends 8 bytes past the 0x2000 committed
  dt_setup(1);
  dt_one(DT_VRAM, DT_LINEAR + 0x1408, DT_DIM(64, 16), DT_DIM(64, 16), 0x1100);
  PASS("s_gsp_transfer_edge1");   // reaching this line is the failure
}
