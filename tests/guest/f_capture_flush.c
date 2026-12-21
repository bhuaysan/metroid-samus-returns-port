// frames: 2
#include "dma_test.h"

// What --capture records for a flush outside a GX command (FlushDataCache, StoreDataCache):
// inside the linear heap only the 32-byte blocks whose bytes differ from what the recording
// holds, one MEMORY record per run of them, cut to the flushed range (issue #185).
// tests/capture-flush-check.py checks the records of frame 0 one by one and compares the
// recording's model heap with this program's heap at both RequestDMAs:
//   1. FlushDataCache of the whole heap, one flush for each of its two commits (a flushed range
//      lies in one): every block differs from the zeros a replay starts with, so one record of
//      0x2000 bytes for each;
//   2. the same flushes again: nothing;
//   3. three bytes changed, StoreDataCache of 0x10-0x2000 and of 0x2000-0x3000: the last block of
//      page 0 and the first of page 1 are one run over the page boundary (0xFE0+0x40), 0x2040 its
//      own block;
//   4. two bytes changed, FlushDataCache of 0x11+0x3 and of 0x3FF0+0x10: each record is cut to
//      the flushed range, not widened to its block;
//   5. the RequestDMA's compare then finds nothing changed: the flushes kept the recording's copy
//      of the heap; frame 1 records no heap byte.
// The program itself only has to run to its end; the checker is what can fail.
#define HEAP ((volatile uint8_t*)DT_LINEAR)

static uint32_t cache_op(uint32_t header, uint32_t addr, uint32_t size) {
  uint32_t* cmd = t_cmd();
  cmd[0] = header; cmd[1] = addr; cmd[2] = size; cmd[3] = 0; cmd[4] = 0xFFFF8001u;
  struct Regs r = {{dt_gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);                                 // SendSyncRequest
  return r.r[0] == 0 ? cmd[1] : r.r[0];
}
#define FLUSH(addr, size) CHECK(cache_op(0x00080082u, (addr), (size)) == 0)   // FlushDataCache
#define STORE(addr, size) CHECK(cache_op(0x001F0082u, (addr), (size)) == 0)   // StoreDataCache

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
  FLUSH(DT_LINEAR, 0x2000);                           // 1
  FLUSH(DT_LINEAR + 0x2000, 0x2000);
  FLUSH(DT_LINEAR, 0x2000);                           // 2
  FLUSH(DT_LINEAR + 0x2000, 0x2000);
  HEAP[0x0FFF] ^= 0xFF;                               // 3
  HEAP[0x1000] ^= 0xFF;
  HEAP[0x2050] ^= 0xFF;
  STORE(DT_LINEAR + 0x10, 0x1FF0);
  STORE(DT_LINEAR + 0x2000, 0x1000);
  HEAP[0x0012] ^= 0xFF;                               // 4
  HEAP[0x3FE4] ^= 0xFF;
  HEAP[0x3FFF] ^= 0xFF;
  FLUSH(DT_LINEAR + 0x11, 0x3);
  FLUSH(DT_LINEAR + 0x3FF0, 0x10);
  dma_and_two_idles();                                // 5, frame 0 ends
  dma_and_two_idles();                                // frame 1 ends
  PASS("capture_flush");
  for (;;) vb_wait(vb_done);                          // the next idle is the END
}
