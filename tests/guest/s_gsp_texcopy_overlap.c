// expect-stop: TextureCopy 0x30000000+0x390 to 0x30000380+0x460
#include "transfer_test.h"
void test_main(void) {   // an output that shares 0x10 bytes with the input
  dt_setup(1);
  tc_one(DT_LINEAR, DT_LINEAR + 0x380u, 0x300, TC_DIM(5, 1), TC_DIM(4, 2), 0xC);
  PASS("s_gsp_texcopy_overlap");   // reaching this line is the failure
}
