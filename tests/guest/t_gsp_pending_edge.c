#include "transfer_test.h"

// Exactly 0x34 pending completions are legal (the maximum count for non-PDC interrupts, 3dbrew
// "GSP Shared Memory", https://www.3dbrew.org/wiki/GSP_Shared_Memory, Interrupt Queue): all of
// them are delivered in one idle, in an empty interrupt queue of 0x34 entries
// (s_gsp_pending_bound sends one more and stops).
void test_main(void) {
  dt_setup(1);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  for (uint32_t i = 0; i < 0x34; ++i) {
    dt_entry(GSP_QUEUE[0], DT_VRAM, DT_LINEAR, DT_DIM(64, 16), DT_DIM(64, 16), 0x0000);
    GSP_QUEUE[1] = 1;
    CHECK(gsp_trigger(dt_gsp) == 0);
  }
  CHECK(VB_QUEUE[1] == 0 && vb_count == 0);           // nothing is written before the idle
  CHECK(vb_wait(vb_done) == 0);
  CHECK(vb_count == 0x34 && vb_seen[0] == 4 && vb_seen[7] == 4);   // every one, none lost
  CHECK(VB_QUEUE[0] == 0 && VB_QUEUE[1] == 0);        // the index wrapped around the whole list
  PASS("gsp_pending_edge");
}
