// expect-stop: DSP InvalidateDCache 0x30000000+0x40 word 3 0x0 process 0xffff8000
#include "dsp_cache_test.h"
void test_main(void) {   // another process handle
  dc_linear();
  const uint32_t dsp = dsp_session();
  dc_call(dsp, 0x00140082u, DC_LINEAR, 0x40, 0, 0xFFFF8000u);
  PASS("s_dsp_invalidate_process");   // reaching this line is the failure
}
