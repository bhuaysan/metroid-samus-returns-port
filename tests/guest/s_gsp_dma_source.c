// expect-stop: RequestDMA 0x30001ff0 to 0x1f000000 size 0x20 flush 1
#include "dma_test.h"
void test_main(void) {   // the source runs past the committed linear memory
  dt_setup(1);
  dma_one(DT_LINEAR + 0x1FF0, DT_VRAM, 0x20, 1);
  PASS("s_gsp_dma_source");   // reaching this line is the failure
}
