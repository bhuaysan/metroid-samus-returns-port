// expect-stop: DisplayTransfer 0x1f000000 to 0x30000004
#include "transfer_test.h"
void test_main(void) {   // an output address not aligned to 8 bytes
  dt_setup(1);
  dt_one(DT_VRAM, DT_LINEAR + 4, DT_DIM(64, 16), DT_DIM(64, 16), 0x0000);
  PASS("s_gsp_transfer_unaligned");   // reaching this line is the failure
}
