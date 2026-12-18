// frames: 3
#include "dma_test.h"

// What --capture compares of the linear heap at the first and last byte of a page and of a
// 32-byte block. Same shape as f_capture_heap (4 pages, three RequestDMAs);
// tests/capture-heap-edge-check.py compares the recording's model heap with this program's heap at
// each RequestDMA. Frame 1 changes five bytes, each the only change in its 32-byte block and none
// next to another changed block:
//   0x0000  the first byte of page 0 (a page compare that skips its first byte misses it);
//   0x1FFF  the last byte of page 1 (a page compare that skips its last byte misses it);
//   0x2040  the first byte of a block in the middle of page 2 (a block compare that skips its
//           first byte misses it, though the page itself is found changed by the other change);
//   0x209F  the last byte of another block of page 2 (the same, for the last byte);
//   0x3FFF  the last byte of the heap.
// The program itself only has to run to its end; the checker is what can fail.
#define HEAP ((volatile uint8_t*)DT_LINEAR)

static void dma_and_two_idles(void) {
  dma_entry(GSP_QUEUE[0], DT_LINEAR, DT_VRAM + 0x100, 0x40, 0);
  GSP_QUEUE[1] = 1;
  CHECK(gsp_trigger(dt_gsp) == 0);
  CHECK(vb_wait(vb_done) == 0);                       // the idle that delivers the DMA's end
  CHECK(vb_wait(vb_done) == 0);                       // the idle that raises the VBlank pair
}

void test_main(void) {
  dt_setup(1);
  struct Regs l = {{0x10003, 0, 0, 0x2000, 3, 0}};    // two more pages of linear memory
  svc_call(0x01, &l);
  CHECK(l.r[0] == 0);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  for (uint32_t i = 0; i < 0x4000; ++i) HEAP[i] = (uint8_t)(i * 7 + 1);
  dma_and_two_idles();                                // frame 0 ends
  HEAP[0x0000] ^= 0xFF;
  HEAP[0x1FFF] ^= 0xFF;
  HEAP[0x2040] ^= 0xFF;
  HEAP[0x209F] ^= 0xFF;
  HEAP[0x3FFF] ^= 0xFF;
  dma_and_two_idles();                                // frame 1 ends
  dma_and_two_idles();                                // frame 2 ends
  PASS("capture_heap_edge");
  for (;;) vb_wait(vb_done);                          // the next idle is the END
}
