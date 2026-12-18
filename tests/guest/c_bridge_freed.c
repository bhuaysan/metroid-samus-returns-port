#include "dma_test.h"

// capture.cpp's write tracking (b): the re-guard may bridge a gap of guarded pages with one
// mprotect(PROT_READ), never a freed page. P2 and P3 are committed on their own; a compare guards
// P0..P3, then P2 is freed (PROT_NONE, svc_memory.cpp; its guard bit stays). Writes to P1 and P3
// fault, and the next compare guards P1 and P3 again: the gap P2 is freed, so a bridge over it
// would make it readable. The read of P2 must still kill the process. tests/guest/run.sh runs this
// program as every c_ program (without --capture), and once more with --capture: each run must end
// in SIGSEGV (exit 139) after "debug: VRAM read", before any PASS.
void test_main(void) {
  dt_setup(1);                                        // P0, P1
  struct Regs a = {{0x10003, 0, 0, 0x1000, 3, 0}};    // P2, freed below
  svc_call(0x01, &a);
  CHECK(a.r[0] == 0 && a.r[1] == DT_LINEAR + 0x2000);
  struct Regs b = {{0x10003, 0, 0, 0x1000, 3, 0}};    // P3
  svc_call(0x01, &b);
  CHECK(b.r[0] == 0 && b.r[1] == DT_LINEAR + 0x3000);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  volatile uint32_t* p1 = (volatile uint32_t*)(DT_LINEAR + 0x1000);
  volatile uint32_t* p2 = (volatile uint32_t*)(DT_LINEAR + 0x2000);
  volatile uint32_t* p3 = (volatile uint32_t*)(DT_LINEAR + 0x3000);
  p1[0] = 1;
  p2[0] = 2;
  p3[0] = 3;
  dma_one(DT_LINEAR, DT_VRAM, 4, 1);                  // the compare guards P0..P3
  CHECK(vb_wait(vb_done) == 0);                       // the DMA's end
  CHECK(vb_wait(vb_done) == 0);                       // pair 1
  struct Regs f = {{0x10001, DT_LINEAR + 0x2000, 0, 0x1000, 0, 0}};   // ControlMemory free
  svc_call(0x01, &f);
  CHECK(f.r[0] == 0);
  p1[1] = 1;                                          // P1 and P3 dirty, P2 between them
  p3[1] = 1;
  dma_entry(GSP_QUEUE[0], DT_LINEAR, DT_VRAM, 4, 1);  // the compare guards P1 and P3 again
  GSP_QUEUE[1] = 1;
  CHECK(gsp_trigger(dt_gsp) == 0);
  CHECK(vb_wait(vb_done) == 0);
  t_print("VRAM read");
  if (p2[0] == 0x12345678u) t_print("unreachable");   // the host kills the process here
  PASS("c_bridge_freed");   // reaching this line is the failure
}
