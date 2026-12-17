// expect-stop: no guest thread can run
#include "dsp_edge_test.h"
// DSP keeps its own reference to the pipe event, so closing the caller's last handle does not
// delete the object the next SetSemaphore signals. Fresh events are made afterwards, so that a
// deleted event's memory would be handed out again and a stale pointer could signal one of them.
// Nothing may signal them: the wait on all four blocks and the loader stops the process; had one
// been signalled through the stale pointer, the wait would return.
void test_main(void) {
  uint32_t event;
  const uint32_t dsp = dsp_ready(&event);
  struct Regs x = {{event, 0, 0, 0, 0, 0}};
  svc_call(0x23, &x);                                 // CloseHandle: the only handle
  CHECK(x.r[0] == 0);
  uint32_t list[4];
  for (uint32_t i = 0; i < 4; ++i) {
    list[i] = dsp_new_event(i & 1);                   // both reset types
    CHECK(list[i] != 0);
  }
  dsp_write_pipe(dsp, 2, 0);
  dsp_set_semaphore(dsp, 0x4000);                     // signals the pipe event, not these four
  CHECK(t_cmd()[1] == 0);
  struct Regs w = {{0xFFFFFFFFu, (uint32_t)list, 4, 0, 0xFFFFFFFFu, 0}};
  svc_call(0x25, &w);
  PASS("s_dsp_event_alive");   // reaching this line is the failure
}
