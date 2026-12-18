// expect-stop: TextureCopy size 0xb0 in 0x00010005 out 0x00020004 flags 0x0000000c
#include "transfer_test.h"
void test_main(void) {   // a size under 192 bytes with gaps
  dt_setup(1);
  tc_one(DT_VRAM, DT_LINEAR, 0xB0, TC_DIM(5, 1), TC_DIM(4, 2), 0xC);
  PASS("s_gsp_texcopy_small");   // reaching this line is the failure
}
