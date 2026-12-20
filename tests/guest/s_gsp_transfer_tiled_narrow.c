// expect-stop: DisplayTransfer 32x512 to 32x512 flags 0x02000020
#include "transfer_test.h"
void test_main(void) {   // tiled to tiled with 2x2: a width under 64
  dt_setup(1);
  dt_one(DT_VRAM, DT_VRAM + 0x5E0000, DT_DIM(32, 512), DT_DIM(32, 512), 0x02000020);
  PASS("s_gsp_transfer_tiled_narrow");   // reaching this line is the failure
}
