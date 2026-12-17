// expect-stop: RegisterInterruptEvents interrupt 2 channel 2 handle
#include "dsp_edge_test.h"
void test_main(void) {   // word 3 is the descriptor 0x0; interrupt, channel and event are right
  const uint32_t dsp = dsp_session();
  dsp_register_raw(dsp, 2, 2, 1, dsp_new_event(1));
  PASS("s_dsp_register_word3");   // reaching this line is the failure
}
