// expect-stop: RequestDMA 0x30000000 to 0x30001000 size 0x100 flush 1
#include "dma_test.h"
void test_main(void) {   // a destination outside VRAM
  dt_setup(1);
  dma_one(DT_LINEAR, DT_LINEAR + 0x1000, 0x100, 1);
  PASS("s_gsp_dma_linear");   // reaching this line is the failure
}
