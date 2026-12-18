// expect-stop: TextureCopy size 0x0 in 0x00000000 out 0x00000000 flags 0x00000008
#include "transfer_test.h"
void test_main(void) {   // a contiguous copy under 16 bytes ("the size must be at least 16")
  dt_setup(1);
  tc_one(DT_VRAM, DT_LINEAR, 0, 0, 0, 0x8);
  PASS("s_gsp_texcopy_small_contiguous");   // reaching this line is the failure
}
