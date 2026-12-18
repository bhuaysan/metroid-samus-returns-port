// expect-stop: DisplayTransfer 64x16 to 64x16 flags 0x00001002
#include "transfer_test.h"
void test_main(void) {   // bit 1, linear->tiled: another mode
  dt_setup(1);
  dt_one(DT_VRAM, DT_LINEAR, DT_DIM(64, 16), DT_DIM(64, 16), 0x00001002);
  PASS("s_gsp_transfer_mode");   // reaching this line is the failure
}
