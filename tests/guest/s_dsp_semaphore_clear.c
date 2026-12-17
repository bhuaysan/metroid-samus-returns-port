// expect-stop: no guest thread can run
#include "dsp_edge_test.h"
// The semaphore event starts clear: a wait on it blocks, and with no other thread to signal it
// the loader stops the process. An event that started signalled would return.
void test_main(void) {
  const uint32_t dsp = dsp_session();
  const uint32_t sem = dsp_semaphore_event(dsp);
  CHECK(sem != 0);
  dsp_wait_one(sem);
  PASS("s_dsp_semaphore_clear");   // reaching this line is the failure
}
