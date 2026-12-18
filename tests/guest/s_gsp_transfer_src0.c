// expect-stop: DisplayTransfer 0x30001008 to 0x1f000000
#include "transfer_test.h"
void test_main(void) {   // input format 0, RGBA8: 0x1000 bytes: the source buffer ends 8 bytes past the 0x2000 committed
  dt_setup(1);
  dt_one(DT_LINEAR + 0x1008, DT_VRAM, DT_DIM(64, 16), DT_DIM(64, 16), 0x0000);
  PASS("s_gsp_transfer_src0");   // reaching this line is the failure
}
