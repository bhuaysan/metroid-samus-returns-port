// expect-stop: ConvertProcessAddressFromDspDram 0x0001c000
#include "dsp_edge_test.h"
void test_main(void) {   // the first DSP address past the second area (0x18000-0x1BFFF)
  uint32_t event;
  const uint32_t dsp = dsp_ready(&event);
  dsp_convert(dsp, 0x1C000);
  PASS("s_dsp_convert_second_end");   // reaching this line is the failure
}
