// expect-stop: DisplayTransfer 256x16 to 256x16 flags 0x02000020
#include "transfer_test.h"
void test_main(void) {   // tiled to tiled with 2x2: a height under 32
  dt_setup(1);
  dt_one(DT_VRAM, DT_VRAM + 0x5E0000, DT_DIM(256, 16), DT_DIM(256, 16), 0x02000020);
  PASS("s_gsp_transfer_tiled_short");   // reaching this line is the failure
}
