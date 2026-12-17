// expect-stop: ConvertProcessAddressFromDspDram 0x0000c000
#include "dsp_test.h"
void test_main(void) {   // the first DSP address past the first area
  uint32_t event;
  const uint32_t dsp = dsp_ready(&event);
  dsp_convert(dsp, 0xC000);
  PASS("s_dsp_convert_outside");   // reaching this line is the failure
}
