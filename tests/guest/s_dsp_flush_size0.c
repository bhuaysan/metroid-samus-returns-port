// expect-stop: DSP FlushDataCache 0x30000000+0x0 word 3 0x0 process 0xffff8001
#include "dsp_cache_test.h"
void test_main(void) {   // a size of 0
  dc_linear();
  const uint32_t dsp = dsp_session();
  dc_call(dsp, 0x00130082u, DC_LINEAR, 0, 0, 0xFFFF8001u);
  PASS("s_dsp_flush_size0");   // reaching this line is the failure
}
