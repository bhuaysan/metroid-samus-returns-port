// expect-stop: ConvertProcessAddressFromDspDram 0x00008000
#include "dsp_edge_test.h"
void test_main(void) {   // an address inside the first area, before LoadComponent mapped DSP memory
  const uint32_t dsp = dsp_session();
  dsp_convert(dsp, 0x8000);
  PASS("s_dsp_convert_early");   // reaching this line is the failure
}
