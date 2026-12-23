// frames: 5
#include "cfg_test.h"
#include "dma_test.h"

// capture.cpp's write tracking: (a) a write fault unguards the guarded, writable pages after the
// faulting one with it that were written before (all of them here, frame 0 wrote every page), (b) the re-guard bridges a gap of guarded pages. tests/guest/run.sh
// runs this program under --capture --measure 1 and reads each frame's "guest: MEASURE faults"
// line (faults, re-guard mprotect calls, pages). Heap pages P0..P23 (0x1000 bytes each,
// 0x30000000 + 0x1000 * n): P0..P19 read-write, P20 read-write and freed in frame 1 after a
// compare guarded it (its guard bit stays, stale), P21 read-write, P22 committed read-only (never
// guarded, compared at every command), P23 read-write; nothing is committed after P23.
//   frame 0: every writable page written; the compare guards them (not in a window).
//   frame 1: P20 freed; P0..P11 written in order. The fault on P0 unguards P0..P19 (up to the
//            freed P20): 1 fault; one guard call of the 20 pages (the 8 written ahead compare
//            equal, no record).
//   frame 2: P19, P21, P23 written. 3 faults (P19's run stops at the freed P20, P21's at the
//            read-only P22, P23's at the end), and 3 guard calls of one page each (no bridge over
//            the freed P20 nor over the dirty P22).
//   frame 3: P0 and P10 written: 1 fault (P0..P19), one guard call of 20 pages.
//   frame 4: nothing written: no fault, no guard call.
#define PAGE(n) ((volatile uint8_t*)(DT_LINEAR + 0x1000u * (n)))

static void dma_wait(void) {
  dma_entry(GSP_QUEUE[0], DT_LINEAR, DT_VRAM + 0x100, 0x40, 0);
  GSP_QUEUE[1] = 1;
  CHECK(gsp_trigger(dt_gsp) == 0);
  CHECK(vb_wait(vb_done) == 0);                       // the idle that delivers the DMA's end
}
static void idle(void) { CHECK(vb_wait(vb_done) == 0); }   // the idle that raises the VBlank pair

static void commit(uint32_t n, uint32_t pages, uint32_t perm) {
  struct Regs l = {{0x10003, 0, 0, 0x1000u * pages, perm, 0}};   // ControlMemory: commit linear
  svc_call(0x01, &l);
  CHECK(l.r[0] == 0 && l.r[1] == DT_LINEAR + 0x1000u * n);
}

void test_main(void) {
  dt_setup(1);                                        // P0, P1
  commit(2, 18, 3);                                   // P2..P19
  commit(20, 1, 3);
  commit(21, 1, 3);
  commit(22, 1, 1);                                   // read-only
  commit(23, 1, 3);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  for (uint32_t n = 0; n < 24; ++n)                   // frame 0
    if (n != 22) PAGE(n)[0] = (uint8_t)(n + 1);
  dma_wait();
  idle();
  struct Regs f = {{0x10001, DT_LINEAR + 0x14000, 0, 0x1000, 0, 0}};   // frame 1: free P20
  svc_call(0x01, &f);
  CHECK(f.r[0] == 0);
  for (uint32_t n = 0; n < 12; ++n) PAGE(n)[1] = 1;
  dma_wait();
  idle();
  PAGE(19)[2] = 2; PAGE(21)[2] = 2; PAGE(23)[2] = 2;   // frame 2
  dma_wait();
  idle();
  PAGE(0)[3] = 3; PAGE(10)[3] = 3;                     // frame 3
  dma_wait();
  idle();
  dma_wait();                                         // frame 4
  idle();
  CHECK(PAGE(11)[1] == 1 && PAGE(23)[2] == 2 && PAGE(10)[3] == 3 && PAGE(22)[0] == 0);
  PASS("fault_ahead");
  for (;;) vb_wait(vb_done);                          // the next idle is the END
}
