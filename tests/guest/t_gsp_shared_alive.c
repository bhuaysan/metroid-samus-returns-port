#include "gsp_test.h"

// GSP keeps its own reference to the shared memory block, so closing the only handle to it
// does not delete the object the queue is read through. Fresh objects are made afterwards, so
// that a deleted block's memory would be handed out again and its mapped address read as
// zero.
void test_main(void) {
  const uint32_t gsp = gsp_session();
  gsp_acquire(gsp, 0, 0, 0xFFFF8001u);
  const uint32_t block = gsp_register(gsp, 1, 0, gsp_new_event());
  CHECK(gsp_map(block) == 0);
  struct Regs x = {{block, 0, 0, 0, 0, 0}};
  svc_call(0x23, &x);                                 // CloseHandle: the only handle
  CHECK(x.r[0] == 0);
  for (uint32_t i = 0; i < 4; ++i) CHECK(gsp_new_event() != 0);
  GSP_ENTRY(0)[0] = 5;
  GSP_QUEUE[1] = 1;
  CHECK(gsp_trigger(gsp) == 0 && t_cmd()[1] == 0);
  CHECK(GSP_QUEUE[0] == 1 && GSP_QUEUE[1] == 0);
  PASS("gsp_shared_alive");
}
