// expect-stop: DisplayTransfer 0x1f5ff008 to 0x30000000
#include "transfer_test.h"
void test_main(void) {   // a source 8 bytes past the end of VRAM
  dt_setup(1);
  dt_one(DT_VRAM + 0x5FF008u, DT_LINEAR, DT_DIM(64, 16), DT_DIM(64, 16), 0x0000);
  PASS("s_gsp_transfer_vram");   // reaching this line is the failure
}
