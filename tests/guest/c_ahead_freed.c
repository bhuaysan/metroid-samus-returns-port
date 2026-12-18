#include "dma_test.h"

// capture.cpp's write tracking (a): a write fault on a guarded page unguards the guarded, writable
// pages after it, never a freed one. P2 is committed on its own, written, guarded by a compare and
// then freed (svc_memory.cpp maps it PROT_NONE; its guard bit stays). A write to P1 faults; its
// run must stop at P2, so the write to P2 still kills the process. tests/guest/run.sh runs this
// program as every c_ program (without --capture), and once more with --capture: each run must end
// in SIGSEGV (exit 139) after "debug: VRAM read", before any PASS.
void test_main(void) {
  dt_setup(1);                                        // P0, P1
  struct Regs l = {{0x10003, 0, 0, 0x1000, 3, 0}};    // P2, freed below
  svc_call(0x01, &l);
  CHECK(l.r[0] == 0 && l.r[1] == DT_LINEAR + 0x2000);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  volatile uint32_t* p1 = (volatile uint32_t*)(DT_LINEAR + 0x1000);
  volatile uint32_t* p2 = (volatile uint32_t*)(DT_LINEAR + 0x2000);
  p1[0] = 1;
  p2[0] = 2;
  dma_one(DT_LINEAR + 0x2000, DT_VRAM, 4, 1);         // the compare guards P0..P2
  CHECK(vb_wait(vb_done) == 0);                       // the DMA's end
  CHECK(vb_wait(vb_done) == 0);                       // pair 1
  struct Regs f = {{0x10001, DT_LINEAR + 0x2000, 0, 0x1000, 0, 0}};   // ControlMemory free
  svc_call(0x01, &f);
  CHECK(f.r[0] == 0);
  p1[1] = 1;                                          // faults; its run must not reach P2
  t_print("VRAM read");
  p2[1] = 1;                                          // the host kills the process here
  PASS("c_ahead_freed");   // reaching this line is the failure
}
