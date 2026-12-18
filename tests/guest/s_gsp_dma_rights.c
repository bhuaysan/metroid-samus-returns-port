// expect-stop: RequestDMA without the rendering rights
#include "dma_test.h"
void test_main(void) {   // no AcquireRight
  dt_setup(0);
  dma_one(DT_LINEAR, DT_VRAM, 0x10, 1);
  PASS("s_gsp_dma_rights");   // reaching this line is the failure
}
