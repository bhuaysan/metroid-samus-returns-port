// expect-stop: DisplayTransfer 0x30001400 to 0x1f000000
#include "transfer_test.h"
void test_main(void) {   // RGBA8 input, output format 2: the source needs 0x1000 bytes, not the output's size
  dt_setup(1);
  dt_one(DT_LINEAR + 0x1400, DT_VRAM, DT_DIM(64, 16), DT_DIM(64, 16), 0x2000);
  PASS("s_gsp_transfer_src_out2");   // reaching this line is the failure
}
