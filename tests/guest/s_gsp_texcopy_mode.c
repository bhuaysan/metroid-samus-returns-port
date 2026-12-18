// expect-stop: TextureCopy size 0x300 in 0x00010005 out 0x00020004 flags 0x00000004
#include "transfer_test.h"
void test_main(void) {   // no flag bit 3: the engine would run a DisplayTransfer
  dt_setup(1);
  tc_one(DT_VRAM, DT_LINEAR, 0x300, TC_DIM(5, 1), TC_DIM(4, 2), 0x4);
  PASS("s_gsp_texcopy_mode");   // reaching this line is the failure
}
