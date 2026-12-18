#include "dma_test.h"

// Under --capture a compared page of the linear heap is write-protected, and a write to it is let
// through once (capture.cpp, write tracking). A page the game has freed is no longer guest memory
// (svc_memory.cpp maps it PROT_NONE): a write to it must still kill the process, with or without
// --capture, and not be let through as a tracked write. tests/guest/run.sh runs this program as
// every c_ program (without --capture) and once more with --capture: both runs must end in
// SIGSEGV (exit 139) after "debug: VRAM read", before any PASS.
void test_main(void) {
  dt_setup(1);
  struct Regs l = {{0x10003, 0, 0, 0x1000, 3, 0}};    // one more page, freed below
  svc_call(0x01, &l);
  CHECK(l.r[0] == 0 && l.r[1] == DT_LINEAR + 0x2000);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  volatile uint32_t* page = (volatile uint32_t*)(DT_LINEAR + 0x2000);
  page[0] = 0x12345678u;
  dma_one(DT_LINEAR + 0x2000, DT_VRAM, 4, 1);         // the compare protects the page
  CHECK(vb_wait(vb_done) == 0);                       // the DMA's end
  CHECK(vb_wait(vb_done) == 0);                       // pair 1
  struct Regs f = {{0x10001, DT_LINEAR + 0x2000, 0, 0x1000, 0, 0}};   // ControlMemory free
  svc_call(0x01, &f);
  CHECK(f.r[0] == 0);
  t_print("VRAM read");
  page[1] = 1;                                        // the host kills the process here
  PASS("c_capture_freed");   // reaching this line is the failure
}
