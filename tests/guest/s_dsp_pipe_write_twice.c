// expect-stop: WriteProcessPipe twice
#include "dsp_edge_test.h"
void test_main(void) {   // only the start-up write is answered, once
  uint32_t event;
  const uint32_t dsp = dsp_ready(&event);
  dsp_write_pipe(dsp, 2, 0);
  CHECK(t_cmd()[1] == 0);
  dsp_write_pipe(dsp, 2, 0);
  PASS("s_dsp_pipe_write_twice");   // reaching this line is the failure
}
