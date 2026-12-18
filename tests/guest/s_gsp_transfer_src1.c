// expect-stop: DisplayTransfer 0x30001408 to 0x1f000000
#include "transfer_test.h"
void test_main(void) {   // input format 1, RGB8: 0xC00 bytes: the source buffer ends 8 bytes past the 0x2000 committed
  dt_setup(1);
  dt_one(DT_LINEAR + 0x1408, DT_VRAM, DT_DIM(64, 16), DT_DIM(64, 16), 0x1100);
  PASS("s_gsp_transfer_src1");   // reaching this line is the failure
}
