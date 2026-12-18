// expect-stop: no guest thread can run
#include "dsp_edge_test.h"
// The semaphore event is ONESHOT: a wait that returns clears it, so the second wait blocks and
// the loader stops the process. A STICKY event would return both times.
void test_main(void) {
  const uint32_t dsp = dsp_session();
  const uint32_t sem = dsp_semaphore_event(dsp);
  CHECK(sem != 0);
  struct Regs s = {{sem, 0, 0, 0, 0, 0}};
  svc_call(0x18, &s);                                 // SignalEvent
  CHECK(s.r[0] == 0);
  dsp_wait_one(sem);                                  // returns at once and clears it
  dsp_wait_one(sem);
  PASS("s_dsp_semaphore_oneshot");   // reaching this line is the failure
}
