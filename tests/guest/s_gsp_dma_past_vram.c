// expect-stop: RequestDMA 0x30000000 to 0x1f5fff80 size 0x100 flush 1
#include "dma_test.h"
void test_main(void) {   // the destination runs past the end of VRAM
  dt_setup(1);
  dma_one(DT_LINEAR, DT_VRAM + 0x5FFF80, 0x100, 1);
  PASS("s_gsp_dma_past_vram");   // reaching this line is the failure
}
