// expect-stop: WriteProcessPipe first halfword 0x2
#include "dsp_test.h"
void test_main(void) {   // a wake-up before the sleep's reply was read stops
  uint32_t event;
  const uint32_t dsp = dsp_ready(&event);
  dsp_write_pipe(dsp, 2, 0);
  dsp_write_pipe(dsp, 2, 3);                          // sleep; its 1 is not read
  dsp_write_pipe(dsp, 2, 2);
  PASS("s_dsp_wake_unread");   // reaching this line is the failure
}
