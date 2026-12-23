#include "dma_test.h"

// Under --capture a predicted page of the linear heap is opened ahead of its write (capture.cpp,
// write tracking (c)). A page the game has freed is never opened: a write to it must still kill
// the process. The page is written after each of eight commands of even frames, so it is on a
// list when it is freed, and two more frames come to that list. tests/guest/run.sh runs this
// program as every c_ program (without --capture) and once more with --capture: both runs must
// end in SIGSEGV (exit 139) after "debug: VRAM read", before any PASS.
static void frame_done(void) {
  dma_entry(GSP_QUEUE[0], DT_LINEAR, DT_VRAM + 0x100, 0x40, 0);
  GSP_QUEUE[1] = 1;
  CHECK(gsp_trigger(dt_gsp) == 0);
  CHECK(vb_wait(vb_done) == 0);
  CHECK(vb_wait(vb_done) == 0);
}

void test_main(void) {
  dt_setup(1);
  struct Regs l = {{0x10003, 0, 0, 0x1000, 3, 0}};    // one more page, freed below
  svc_call(0x01, &l);
  CHECK(l.r[0] == 0 && l.r[1] == DT_LINEAR + 0x2000);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  volatile uint32_t* page = (volatile uint32_t*)(DT_LINEAR + 0x2000);
  for (uint32_t f = 0; f < 8; ++f) {
    if (f % 2 == 0) page[0] = f + 1;
    frame_done();
  }
  struct Regs r = {{0x10001, DT_LINEAR + 0x2000, 0, 0x1000, 0, 0}};   // ControlMemory free
  svc_call(0x01, &r);
  CHECK(r.r[0] == 0);
  frame_done();
  frame_done();
  t_print("VRAM read");
  page[1] = 1;                                        // the host kills the process here
  PASS("c_predict_freed");   // reaching this line is the failure
}
