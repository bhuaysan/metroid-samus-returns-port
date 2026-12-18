// expect-stop: TextureCopy without the rendering rights
#include "transfer_test.h"
void test_main(void) {   // no rendering rights: PPF would not be sent to this process
  dt_setup(0);
  tc_one(DT_VRAM, DT_LINEAR, 0x300, TC_DIM(5, 1), TC_DIM(4, 2), 0xC);
  PASS("s_gsp_texcopy_rights");   // reaching this line is the failure
}
