// expect-stop: TextureCopy size 0x300 in 0x00010000 out 0x00020004 flags 0x0000000c
#include "transfer_test.h"
void test_main(void) {   // an input line width of 0 with gaps (its span would divide by it)
  dt_setup(1);
  tc_one(DT_VRAM, DT_LINEAR, 0x300, TC_DIM(0, 1), TC_DIM(4, 2), 0xC);
  PASS("s_gsp_texcopy_width0_in");   // reaching this line is the failure
}
