// expect-stop: TextureCopy size 0x300 in 0x00010005 out 0x00020000 flags 0x0000000c
#include "transfer_test.h"
void test_main(void) {   // an output line width of 0 with gaps
  dt_setup(1);
  tc_one(DT_VRAM, DT_LINEAR, 0x300, TC_DIM(5, 1), TC_DIM(0, 2), 0xC);
  PASS("s_gsp_texcopy_width0");   // reaching this line is the failure
}
