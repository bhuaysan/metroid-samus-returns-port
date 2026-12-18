// expect-stop: TextureCopy size 0x300 in 0x00010005 out 0x00020004 flags 0x0000010c
#include "transfer_test.h"
void test_main(void) {   // a flag bit other than 2 and 3
  dt_setup(1);
  tc_one(DT_VRAM, DT_LINEAR, 0x300, TC_DIM(5, 1), TC_DIM(4, 2), 0x10C);
  PASS("s_gsp_texcopy_bits");   // reaching this line is the failure
}
