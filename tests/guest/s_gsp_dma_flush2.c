// expect-stop: RequestDMA 0x30000000 to 0x1f000000 size 0x10 flush 2
#include "dma_test.h"
void test_main(void) {   // flush is 0 or 1
  dt_setup(1);
  dma_one(DT_LINEAR, DT_VRAM, 0x10, 2);
  PASS("s_gsp_dma_flush2");   // reaching this line is the failure
}
