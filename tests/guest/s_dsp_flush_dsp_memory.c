// expect-stop: DSP FlushDataCache 0x1ff00000+0x40 word 3 0x0 process 0xffff8001
#include "dsp_cache_test.h"
void test_main(void) {   // a flush in DSP memory: not the GSP heap
  dc_linear();
  uint32_t event = 0;
  const uint32_t dsp = dsp_ready(&event);
  dc_call(dsp, 0x00130082u, 0x1FF00000u, 0x40, 0, 0xFFFF8001u);
  PASS("s_dsp_flush_dsp_memory");   // reaching this line is the failure
}
