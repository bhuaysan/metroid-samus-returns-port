// expect-stop: DSP InvalidateDCache 0x30001fc0+0x80 word 3 0x0 process 0xffff8001
#include "dsp_cache_test.h"
void test_main(void) {   // 0x40 bytes past the linear memory committed
  dc_linear();
  const uint32_t dsp = dsp_session();
  dc_call(dsp, 0x00140082u, DC_LINEAR + 0x1FC0u, 0x80, 0, 0xFFFF8001u);
  PASS("s_dsp_invalidate_unmapped");   // reaching this line is the failure
}
