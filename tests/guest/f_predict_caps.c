// frames: 5
#include "cfg_test.h"
#include "dma_test.h"

// capture.cpp's write tracking past the caps of its prediction (capture_predict.h, issue #309):
// more compares in a frame than it has lists (64) and more written pages in an interval than a
// list holds (512). Every write is recorded all the same: tests/guest/run.sh runs this program
// under --capture and replays the recording (tests/capture-history-check.py caps). Heap pages
// P0..P599, all read-write. Frame 0 writes byte 0 of every page. Each of frames 1-4 has 70
// RequestDMAs: before the first it writes byte 1 of every page, before RequestDMA k (1 to 69)
// byte 2 of page k, each with the frame's number.
#define PAGE(n) ((volatile uint8_t*)(DT_LINEAR + 0x1000u * (n)))
enum { kPageCount = 600, kCommands = 70 };

static void dma_wait(void) {
  dma_entry(GSP_QUEUE[0], DT_LINEAR, DT_VRAM + 0x100, 0x40, 0);
  GSP_QUEUE[1] = 1;
  CHECK(gsp_trigger(dt_gsp) == 0);
  CHECK(vb_wait(vb_done) == 0);                       // the idle that delivers the DMA's end
}
static void idle(void) { CHECK(vb_wait(vb_done) == 0); }   // the idle that raises the VBlank pair

void test_main(void) {
  dt_setup(1);                                        // P0, P1
  struct Regs l = {{0x10003, 0, 0, 0x1000u * (kPageCount - 2), 3, 0}};   // ControlMemory
  svc_call(0x01, &l);
  CHECK(l.r[0] == 0 && l.r[1] == DT_LINEAR + 0x2000);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  for (uint32_t n = 0; n < kPageCount; ++n) PAGE(n)[0] = (uint8_t)(n + 1);   // frame 0
  dma_wait();
  idle();
  for (uint32_t f = 1; f <= 4; ++f) {
    for (uint32_t n = 0; n < kPageCount; ++n) PAGE(n)[1] = (uint8_t)f;
    dma_wait();
    for (uint32_t k = 1; k < kCommands; ++k) {
      PAGE(k)[2] = (uint8_t)f;
      dma_wait();
    }
    idle();
  }
  CHECK(PAGE(599)[1] == 4 && PAGE(69)[2] == 4);
  PASS("predict_caps");
  for (;;) vb_wait(vb_done);                          // the next idle is the END
}
