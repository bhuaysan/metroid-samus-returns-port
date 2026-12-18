#include "transfer_test.h"

// A PPF completion pending while 0x33 entries are unread goes to the last free entry, so the
// count reaches 0x34; it is legal (the maximum count for non-PDC interrupts, 3dbrew "GSP Shared
// Memory", https://www.3dbrew.org/wiki/GSP_Shared_Memory, Interrupt Queue; s_gsp_delivery_full
// pins the full list, count 0x34, which stops). t_gsp_delivery_edge pins index 0x33 and a P3D
// raised with 0x33 unread, not this delivery.
void test_main(void) {
  dt_setup(1);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  VB_QUEUE[0] = 0;
  VB_QUEUE[1] = 0x33;
  dt_entry(GSP_QUEUE[0], DT_VRAM, DT_LINEAR, DT_DIM(64, 16), DT_DIM(64, 16), 0x0000);
  GSP_QUEUE[1] = 1;
  CHECK(gsp_trigger(dt_gsp) == 0);
  CHECK(VB_QUEUE[1] == 0x33);                         // nothing is written before the idle
  CHECK(vb_wait(vb_done) == 0);
  CHECK(vb_count == 0x34);                            // the 0x33 unread ones and the PPF
  CHECK(VB_QUEUE[0xC + 0x33] == 4);                   // PPF, in the last free entry
  CHECK(VB_QUEUE[0] == 0 && VB_QUEUE[1] == 0);        // the reader took all, the index wrapped around
  PASS("gsp_pending_ppf_edge");
}
