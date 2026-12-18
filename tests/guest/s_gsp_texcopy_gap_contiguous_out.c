// expect-stop: TextureCopy size 0x300 in 0x00000005 out 0x00020004 flags 0x00000008
#include "transfer_test.h"
void test_main(void) {   // an output gap without flag bit 2
  dt_setup(1);
  tc_one(DT_VRAM, DT_LINEAR, 0x300, TC_DIM(5, 0), TC_DIM(4, 2), 0x8);
  PASS("s_gsp_texcopy_gap_contiguous_out");   // reaching this line is the failure
}
