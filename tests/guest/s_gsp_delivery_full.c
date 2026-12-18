// expect-stop: GSP interrupt queue index 0 count 52
#include "transfer_test.h"
void test_main(void) {   // a PPF pending while client 0's interrupt queue is full (count 0x34)
  dt_setup(1);
  dt_one(DT_VRAM, DT_LINEAR, DT_DIM(64, 16), DT_DIM(64, 16), 0x0000);
  VB_QUEUE[1] = 0x34;
  vb_wait(gsp_new_event());   // nothing can run: the idle delivers the pending PPF
  PASS("s_gsp_delivery_full");   // reaching this line is the failure
}
