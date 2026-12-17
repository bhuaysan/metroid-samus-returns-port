// expect-stop: RegisterInterruptEvents twice
#include "dsp_edge_test.h"
void test_main(void) {   // registration is answered once; a second, valid request is not
  uint32_t event;
  const uint32_t dsp = dsp_ready(&event);             // its registration is the first
  dsp_register_raw(dsp, 2, 2, 0, dsp_new_event(1));
  PASS("s_dsp_register_twice");   // reaching this line is the failure
}
