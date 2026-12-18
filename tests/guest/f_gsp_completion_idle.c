// frames: 2
#include "transfer_test.h"

// An idle that delivers only GX completions is not a frame. The first idle here carries one
// DisplayTransfer's PPF and no VBlank; the run must not count it ("a transfer ends long before
// the next VBlank", gsp_vblank in ipc_gsp.cpp). --frames 2 then ends the run at the first idle
// after the second VBlank PAIR, so the program sees exactly two pairs (ids 2, 3 twice) after the
// PPF before it ends, and a third idle is the END. A build that counts the completions-only idle
// ends one pair early, before the PASS.
void test_main(void) {
  dt_setup(1);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  dt_entry(GSP_QUEUE[0], DT_VRAM, DT_LINEAR, DT_DIM(64, 16), DT_DIM(64, 16), 0x0000);
  GSP_QUEUE[1] = 1;
  CHECK(gsp_trigger(dt_gsp) == 0);
  CHECK(vb_wait(vb_done) == 0);                       // the idle that delivers the PPF only
  CHECK(vb_count == 1 && vb_seen[0] == 4);
  CHECK(vb_wait(vb_done) == 0);                       // first VBlank pair
  CHECK(vb_count == 3 && vb_seen[1] == 2 && vb_seen[2] == 3);
  CHECK(vb_wait(vb_done) == 0);                       // second VBlank pair
  CHECK(vb_count == 5 && vb_seen[3] == 2 && vb_seen[4] == 3);
  PASS("gsp_completion_idle");
  for (;;) vb_wait(vb_done);                          // the next idle ends the run
}
