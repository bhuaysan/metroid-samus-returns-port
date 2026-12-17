// expect-stop: WriteProcessPipe first halfword 0x2
#include "dsp_test.h"
void test_main(void) {   // the wake-up value: only the start-up write is answered
  uint32_t event;
  const uint32_t dsp = dsp_ready(&event);
  dsp_write_pipe(dsp, 2, 2);
  PASS("s_dsp_pipe_wakeup");   // reaching this line is the failure
}
