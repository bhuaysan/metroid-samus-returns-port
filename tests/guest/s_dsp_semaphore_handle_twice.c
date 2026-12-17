// expect-stop: GetSemaphoreEventHandle twice
#include "dsp_edge_test.h"
void test_main(void) {   // the handle is handed out once; the second request is not answered
  const uint32_t dsp = dsp_session();
  CHECK(dsp_semaphore_event(dsp) != 0);
  dsp_semaphore_event(dsp);
  PASS("s_dsp_semaphore_handle_twice");   // reaching this line is the failure
}
