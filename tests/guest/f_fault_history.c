// frames: 15
#include "cfg_test.h"
#include "dma_test.h"

// capture.cpp's write tracking (a): a write fault unguards the pages after the faulting one that
// were written at one of their last 8 compares. A page that stops being written is left guarded
// after 8 compares, one that starts again is opened ahead again, and whichever the tracking does,
// every write is recorded. tests/guest/run.sh runs this program under --capture --measure 1 and
// reads each frame's "guest: MEASURE faults" line (faults, re-guard mprotect calls, pages) and the
// recording (tests/capture-history-check.py); tests/guest/state_frames.sh saves it at every frame
// and loads it, which starts with no history. Heap pages P0..P15 (0x1000 bytes each, 0x30000000 +
// 0x1000 * n), all read-write, one RequestDMA a frame. Byte 1 of page n in frame f gets f.
//   frame 0: every page written (not in a window).
//   frames 1-8: P0 written: 1 fault, which opens P0..P15 (all written 1 to 8 compares ago): one
//            guard call of 16 pages.
//   frame 9: P0: 1 fault, P0 alone (the others were not written at their last 8 compares).
//   frame 10: P0, P5: 2 faults; two guard calls, a page each.
//   frame 11: P0: the fault opens P0..P5 (P5 was written): 1 fault, 6 pages.
//   frame 12: P0, P5: P5 is open already: 1 fault, 6 pages.
//   frame 13: P12 written with the byte it holds: 1 fault, 1 page; no record.
//   frame 14: P8: the fault opens P8..P12 (P12's write faulted, though it changed nothing): 1
//            fault, 5 pages.
#define PAGE(n) ((volatile uint8_t*)(DT_LINEAR + 0x1000u * (n)))

static void frame_done(void) {
  dma_entry(GSP_QUEUE[0], DT_LINEAR, DT_VRAM + 0x100, 0x40, 0);
  GSP_QUEUE[1] = 1;
  CHECK(gsp_trigger(dt_gsp) == 0);
  CHECK(vb_wait(vb_done) == 0);                       // the idle that delivers the DMA's end
  CHECK(vb_wait(vb_done) == 0);                       // the idle that raises the VBlank pair
}

void test_main(void) {
  dt_setup(1);                                        // P0, P1
  struct Regs l = {{0x10003, 0, 0, 0x1000u * 14, 3, 0}};   // ControlMemory: commit P2..P15
  svc_call(0x01, &l);
  CHECK(l.r[0] == 0 && l.r[1] == DT_LINEAR + 0x2000);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  for (uint32_t n = 0; n < 16; ++n) PAGE(n)[0] = (uint8_t)(n + 1);   // frame 0
  frame_done();
  for (uint32_t f = 1; f <= 9; ++f) {                 // frames 1-9
    PAGE(0)[1] = (uint8_t)f;
    frame_done();
  }
  PAGE(0)[1] = 10; PAGE(5)[1] = 10;                   // frame 10
  frame_done();
  PAGE(0)[1] = 11;                                    // frame 11
  frame_done();
  PAGE(0)[1] = 12; PAGE(5)[1] = 12;                   // frame 12
  frame_done();
  PAGE(12)[0] = 13;                                   // frame 13: the byte it holds
  frame_done();
  PAGE(8)[1] = 14;                                    // frame 14
  frame_done();
  CHECK(PAGE(0)[1] == 12 && PAGE(5)[1] == 12 && PAGE(8)[1] == 14 && PAGE(12)[0] == 13);
  PASS("fault_history");
  for (;;) vb_wait(vb_done);                          // the next idle is the END
}
