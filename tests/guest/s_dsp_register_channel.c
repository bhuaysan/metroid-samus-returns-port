// expect-stop: RegisterInterruptEvents interrupt 2 channel 3 handle
#include "dsp_edge_test.h"
void test_main(void) {   // interrupt 2 is right, channel 3 is not: only channel 2 (audio)
  const uint32_t dsp = dsp_session();
  dsp_register_raw(dsp, 2, 3, 0, dsp_new_event(1));
  PASS("s_dsp_register_channel");   // reaching this line is the failure
}
