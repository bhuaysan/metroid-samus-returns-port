// expect-stop: GSP: 0x34 completion interrupts pending
#include "transfer_test.h"
void test_main(void) {   // 0x35 transfers, no idle between: 0x34 completions fit, the 0x35th stops
  dt_setup(1);
  for (uint32_t i = 0; i < 0x35; ++i) {
    dt_entry(GSP_QUEUE[0], DT_VRAM, DT_LINEAR, DT_DIM(64, 16), DT_DIM(64, 16), 0x0000);
    GSP_QUEUE[1] = 1;
    gsp_trigger(dt_gsp);
  }
  PASS("s_gsp_pending_bound");   // reaching this line is the failure
}
