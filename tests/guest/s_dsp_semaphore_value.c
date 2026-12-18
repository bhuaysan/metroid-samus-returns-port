// expect-stop: SetSemaphore 0x4001
#include "dsp_edge_test.h"
void test_main(void) {   // only 0x4000 is answered; the halfword 0x4001 is not
  uint32_t event;
  const uint32_t dsp = dsp_ready(&event);
  dsp_set_semaphore(dsp, 0x4001);
  PASS("s_dsp_semaphore_value");   // reaching this line is the failure
}
