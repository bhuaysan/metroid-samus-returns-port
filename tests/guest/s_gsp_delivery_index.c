// expect-stop: GSP interrupt queue index 52 count 0
#include "transfer_test.h"
void test_main(void) {   // a PPF pending while the queue's index byte is 0x34 (one past the list)
  dt_setup(1);
  dt_one(DT_VRAM, DT_LINEAR, DT_DIM(64, 16), DT_DIM(64, 16), 0x0000);
  VB_QUEUE[0] = 0x34;
  vb_wait(gsp_new_event());   // nothing can run: the idle delivers the pending PPF
  PASS("s_gsp_delivery_index");   // reaching this line is the failure
}
