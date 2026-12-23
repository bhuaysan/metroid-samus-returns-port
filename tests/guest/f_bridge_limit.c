// frames: 4
#include "cfg_test.h"
#include "dma_test.h"

// capture.cpp's write tracking: the limits of the pages a fault opens ahead (a), at most 32 after
// the faulting one and none past 8 in a row that were not written at one of their last 8 compares,
// and the bridged re-guard (b), which spans a gap of guarded pages whatever its width. A page
// opened ahead is dirty, so a write to it that does not fault is still compared. tests/guest/run.sh
// runs this program under --capture --measure 1 and reads each frame's "guest: MEASURE faults"
// line (faults, re-guard mprotect calls, pages). Heap pages P0..P59 (0x1000 bytes each,
// 0x30000000 + 0x1000 * n), all read-write.
//   frame 0: P0..P33, P41 and P50 written; the others never are (the compare finds them equal).
//            Every page guarded (not in a window).
//   frame 1: P0, P32, P33, P41, P50 written. The fault on P0 unguards P0..P32 (32 pages ahead,
//            though P33 was written too); the one on P33 unguards P33..P41 (over the 7 pages
//            P34..P40 to P41) and stops before the 8 pages P42..P49: 3 faults. One guard call of
//            P0..P50 (51 pages), bridging those 8.
//   frames 2 and 3: nothing written: no fault, no guard call.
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
  struct Regs l = {{0x10003, 0, 0, 0x1000u * 58, 3, 0}};   // ControlMemory: commit P2..P59
  svc_call(0x01, &l);
  CHECK(l.r[0] == 0 && l.r[1] == DT_LINEAR + 0x2000);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  for (uint32_t n = 0; n < 34; ++n) PAGE(n)[0] = (uint8_t)(n + 1);   // frame 0
  PAGE(41)[0] = 42; PAGE(50)[0] = 51;
  dma_wait();
  idle();
  PAGE(0)[1] = 1; PAGE(32)[1] = 32; PAGE(33)[1] = 33; PAGE(41)[1] = 41; PAGE(50)[1] = 50;   // frame 1
  dma_wait();
  idle();
  dma_wait();                                         // frame 2
  idle();
  dma_wait();                                         // frame 3
  idle();
  CHECK(PAGE(32)[1] == 32 && PAGE(41)[1] == 41 && PAGE(50)[1] == 50 && PAGE(59)[0] == 0);
  PASS("bridge_limit");
  for (;;) vb_wait(vb_done);                          // the next idle is the END
}
