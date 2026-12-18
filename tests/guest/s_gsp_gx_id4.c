// expect-stop: TextureCopy size 0x100040 in 0x00100040 out 0x00000000 flags 0x00000000
#include "transfer_test.h"
void test_main(void) {   // GX command 4 with a DisplayTransfer's words: flags 0, no bit 3, stops
  dt_setup(1);
  dt_entry(0, DT_VRAM, DT_LINEAR, DT_DIM(64, 16), DT_DIM(64, 16), 0x0000);
  GSP_ENTRY(0)[0] = 0x00000004u;
  GSP_QUEUE[1] = 1;
  gsp_trigger(dt_gsp);
  PASS("s_gsp_gx_id4");   // reaching this line is the failure
}
