// expect-stop: TextureCopy 0x30000000+0x390 to 0x1f5ffbb0+0x460
#include "transfer_test.h"
void test_main(void) {   // an output 0x10 bytes past the end of VRAM
  dt_setup(1);
  tc_one(DT_LINEAR, DT_VRAM + 0x5FFBB0u, 0x300, TC_DIM(5, 1), TC_DIM(4, 2), 0xC);
  PASS("s_gsp_texcopy_range");   // reaching this line is the failure
}
