// expect-stop: DisplayTransfer 0x30001808 to 0x1f000000
#include "transfer_test.h"
void test_main(void) {   // input format 2, RGB565: 0x800 bytes: the source buffer ends 8 bytes past the 0x2000 committed
  dt_setup(1);
  dt_one(DT_LINEAR + 0x1808, DT_VRAM, DT_DIM(64, 16), DT_DIM(64, 16), 0x2200);
  PASS("s_gsp_transfer_src2");   // reaching this line is the failure
}
