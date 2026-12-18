// expect-stop: TriggerCmdReqQueue GX command 0x00000006
#include "transfer_test.h"
void test_main(void) {   // GX command 6 is not implemented: it stops, whatever the other words
  dt_setup(1);
  dt_entry(0, DT_VRAM, DT_LINEAR, DT_DIM(64, 16), DT_DIM(64, 16), 0x0000);
  GSP_ENTRY(0)[0] = 0x00000006u;
  GSP_QUEUE[1] = 1;
  gsp_trigger(dt_gsp);
  PASS("s_gsp_gx_id6");   // reaching this line is the failure
}
