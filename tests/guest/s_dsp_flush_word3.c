// expect-stop: DSP FlushDataCache 0x30000000+0x40 word 3 0x1 process 0xffff8001
#include "dsp_cache_test.h"
void test_main(void) {   // word 3 is not zero
  dc_linear();
  const uint32_t dsp = dsp_session();
  dc_call(dsp, 0x00130082u, DC_LINEAR, 0x40, 1, 0xFFFF8001u);
  PASS("s_dsp_flush_word3");   // reaching this line is the failure
}
