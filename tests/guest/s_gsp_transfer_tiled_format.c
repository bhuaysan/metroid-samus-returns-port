// expect-stop: DisplayTransfer 256x512 to 256x512 flags 0x02001020
#include "transfer_test.h"
void test_main(void) {   // tiled to tiled with 2x2: RGBA8 to RGB8, not RGBA8 to RGBA8
  dt_setup(1);
  dt_one(DT_VRAM, DT_VRAM + 0x5E0000, DT_DIM(256, 512), DT_DIM(256, 512), 0x02001020);
  PASS("s_gsp_transfer_tiled_format");   // reaching this line is the failure
}
