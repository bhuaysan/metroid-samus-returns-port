// expect-stop: TextureCopy size 0x300 in 0x00010005 out 0x00000004 flags 0x00000008
#include "transfer_test.h"
void test_main(void) {   // an input gap without flag bit 2
  dt_setup(1);
  tc_one(DT_VRAM, DT_LINEAR, 0x300, TC_DIM(5, 1), TC_DIM(4, 0), 0x8);
  PASS("s_gsp_texcopy_gap_contiguous");   // reaching this line is the failure
}
