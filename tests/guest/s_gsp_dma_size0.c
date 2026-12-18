// expect-stop: RequestDMA 0x30000000 to 0x1f000000 size 0x0 flush 1
#include "dma_test.h"
void test_main(void) {   // a size of 0 is on no page
  dt_setup(1);
  dma_one(DT_LINEAR, DT_VRAM, 0, 1);
  PASS("s_gsp_dma_size0");   // reaching this line is the failure
}
