// frames: 3
#include "dma_test.h"

// What --capture compares of the linear heap. The heap here is 4 pages (0x4000 bytes).
// tests/capture-heap-check.py replays the recording's MEMORY records onto a model heap and, at
// each GX command that reads memory (the three RequestDMAs), compares the whole model with the
// heap this program holds then:
//   frame 0: all 0x4000 bytes written, one RequestDMA: everything is new;
//   frame 1: three isolated changes, each the only one in its page, then a RequestDMA:
//     page 0, offset 0x114: the upper half of its 32-byte block (a block compared on its first
//       16 bytes only misses it);
//     page 1, offset 0x8F5: the upper half of its page (a page fast path that compares the first
//       2 KiB only misses it);
//     page 3, offset 0x004: the last page, behind an unchanged page (a loop that stops one page
//       early misses it; with the page before changed too, the open run would cover it);
//   frame 2: a RequestDMA with nothing changed: no heap bytes are recorded again.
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
  HEAP[0x114] = 0x5A;
  HEAP[0x1000 + 0x8F5] = 0xA5;
  HEAP[0x3000 + 0x004] = 0x77;
  dma_and_two_idles();                                // frame 1 ends
  dma_and_two_idles();                                // frame 2 ends
  PASS("capture_heap");
  for (;;) vb_wait(vb_done);                          // the next idle is the END
}
