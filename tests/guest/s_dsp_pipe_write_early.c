// expect-stop: WriteProcessPipe before LoadComponent
#include "dsp_edge_test.h"
void test_main(void) {   // the start-up write, before LoadComponent
  const uint32_t dsp = dsp_session();
  dsp_write_pipe(dsp, 2, 0);
  PASS("s_dsp_pipe_write_early");   // reaching this line is the failure
}
