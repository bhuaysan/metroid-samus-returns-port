// expect-stop: DisplayTransfer 80x16 to 72x16 flags 0x00001004
#include "transfer_test.h"
void test_main(void) {   // an RGB8 width that is a multiple of 8, not of 16
  dt_setup(1);
  dt_one(DT_VRAM, DT_LINEAR, DT_DIM(80, 16), DT_DIM(72, 16), 0x1004);
  PASS("s_gsp_transfer_align");   // reaching this line is the failure
}
