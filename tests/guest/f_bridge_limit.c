// frames: 4
#include "cfg_test.h"
#include "dma_test.h"

// capture.cpp's write tracking: the bridged re-guard (b) spans a gap of guarded pages, whatever
// its width, and a page unguarded ahead (a) up to the 8th after the fault is dirty, so a write
// to it that does not fault is still recorded. tests/guest/run.sh runs this program under
// --capture --measure 1 and reads each frame's "guest: MEASURE faults" line (faults, re-guard
// mprotect calls, pages). Heap pages P0..P29 (0x1000 bytes each, 0x30000000 + 0x1000 * n), all
// read-write.
//   frame 0: every page written; the compare guards them (not in a window).
//   frame 1: P0, P8, P17, P25 written. The fault on P0 unguards P0..P8, the one on P17
//            P17..P25 (P8 and P25, the 8th page ahead, are written without a fault): 2 faults;
//            the gap P9..P16 is 8 guarded pages, bridged: one guard call of 26 pages.
//   frame 2: P0, P18, P26 written: 2 faults (P0..P8, P18..P26); the gap P9..P17 is 9 guarded
//            pages, bridged: one call of 27 pages.
//   frame 3: nothing written: no fault, no guard call.
#define PAGE(n) ((volatile uint8_t*)(DT_LINEAR + 0x1000u * (n)))

static void dma_wait(void) {
  dma_entry(GSP_QUEUE[0], DT_LINEAR, DT_VRAM + 0x100, 0x40, 0);
  GSP_QUEUE[1] = 1;
  CHECK(gsp_trigger(dt_gsp) == 0);
  CHECK(vb_wait(vb_done) == 0);                       // the idle that delivers the DMA's end
}
static void idle(void) { CHECK(vb_wait(vb_done) == 0); }   // the idle that raises the VBlank pair

void test_main(void) {
  dt_setup(1);                                        // P0, P1
  struct Regs l = {{0x10003, 0, 0, 0x1000u * 28, 3, 0}};   // ControlMemory: commit P2..P29
  svc_call(0x01, &l);
  CHECK(l.r[0] == 0 && l.r[1] == DT_LINEAR + 0x2000);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  for (uint32_t n = 0; n < 30; ++n) PAGE(n)[0] = (uint8_t)(n + 1);   // frame 0
  dma_wait();
  idle();
  PAGE(0)[1] = 1; PAGE(8)[1] = 8; PAGE(17)[1] = 17; PAGE(25)[1] = 25;   // frame 1
  dma_wait();
  idle();
  PAGE(0)[2] = 2; PAGE(18)[2] = 18; PAGE(26)[2] = 26;   // frame 2
  dma_wait();
  idle();
  dma_wait();                                         // frame 3
  idle();
  CHECK(PAGE(8)[1] == 8 && PAGE(25)[1] == 25 && PAGE(26)[2] == 26 && PAGE(29)[0] == 30);
  PASS("bridge_limit");
  for (;;) vb_wait(vb_done);                          // the next idle is the END
}
