// frames: 20
#include "cfg_test.h"
#include "dma_test.h"

// capture.cpp's write tracking (c) and (d) (issue #309): the pages written after a compare of an
// even (odd) frame are opened again at the same place of the next even (odd) one, and a page
// written at 7 of its last 8 compares is not guarded again. Whatever is guessed, every write is
// recorded. tests/guest/run.sh runs this program under --capture --measure 1 and reads each
// frame's "guest: MEASURE faults" line and the recording (tests/capture-history-check.py
// predict); tests/guest/state_frames.sh saves it at every frame and loads it, which starts with
// no prediction. Heap pages P0..P14 (P14 committed alone), one RequestDMA a frame, byte 1 of page
// n written in frame f gets f:
//   P2 in frames 1-12 and 19: written every frame, so left open from the 8th; guarded again once
//   it rests, and its write in frame 19 faults.
//   P0 in every even frame, P12 in the even frames to 14: more than 8 pages apart, so a fault
//   opens neither with the other; from frame 4 on both are opened ahead of the write. From frame
//   16 on P12 is predicted and not written: a wrong guess, compared and found equal.
//   P14 in the even frames to 14, then freed in frame 15 while it is predicted for frame 16.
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
  struct Regs l = {{0x10003, 0, 0, 0x1000u * 12, 3, 0}};   // ControlMemory: commit P2..P13
  svc_call(0x01, &l);
  CHECK(l.r[0] == 0 && l.r[1] == DT_LINEAR + 0x2000);
  struct Regs m = {{0x10003, 0, 0, 0x1000u, 3, 0}};        // and P14 alone
  svc_call(0x01, &m);
  CHECK(m.r[0] == 0 && m.r[1] == DT_LINEAR + 0xE000);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  for (uint32_t n = 0; n < 15; ++n) PAGE(n)[0] = (uint8_t)(n + 1);   // frame 0
  frame_done();
  for (uint32_t f = 1; f <= 19; ++f) {
    if (f == 15) {
      struct Regs r = {{0x10001, DT_LINEAR + 0xE000, 0, 0x1000, 0, 0}};   // ControlMemory free
      svc_call(0x01, &r);
      CHECK(r.r[0] == 0);
    }
    if (f <= 12 || f == 19) PAGE(2)[1] = (uint8_t)f;
    if (f % 2 == 0) {
      PAGE(0)[1] = (uint8_t)f;
      if (f <= 14) { PAGE(12)[1] = (uint8_t)f; PAGE(14)[1] = (uint8_t)f; }
    }
    frame_done();
  }
  CHECK(PAGE(0)[1] == 18 && PAGE(2)[1] == 19 && PAGE(12)[1] == 14);
  PASS("fault_predict");
  for (;;) vb_wait(vb_done);                          // the next idle is the END
}
