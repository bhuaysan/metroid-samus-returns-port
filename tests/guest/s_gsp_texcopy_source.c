// expect-stop: TextureCopy 0x30001c80+0x390 to 0x1f000000+0x460
#include "transfer_test.h"
void test_main(void) {   // an input 0x10 bytes past the linear memory committed
  dt_setup(1);
  tc_one(DT_LINEAR + 0x1C80u, DT_VRAM, 0x300, TC_DIM(5, 1), TC_DIM(4, 2), 0xC);
  PASS("s_gsp_texcopy_source");   // reaching this line is the failure
}
