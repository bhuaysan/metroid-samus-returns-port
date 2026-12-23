// frames: 4
#include "dma_test.h"

// What --capture records for a flush outside a GX command (FlushDataCache, StoreDataCache) inside
// the linear heap: nothing at the flush (issue #283). The blocks that differ from what the
// recording holds are recorded before the next GX command that reads memory, and at the end of a
// frame whose last flush no command followed. tests/capture-flush-check.py checks the records of
// every frame and compares the recording's model heap with this program's heap at both
// RequestDMAs:
//   1. FlushDataCache of the whole heap, one flush for each of its two commits (a flushed range
//      lies in one), then the same flushes again;
//   2. bytes changed between StoreDataCache and FlushDataCache calls of parts of the heap;
//   3. the RequestDMA's compare records all of it, one record of 0x4000 bytes (every block
//      differs from the zeros a replay starts with); frame 1 records no heap byte;
//   4. frame 2 has no command: two bytes changed, one of them flushed. At the frame's end both
//      blocks are recorded, the last records before the FBINFO;
//   5. frame 3 writes without a flush and has no command: no heap byte.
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
  dma_and_two_idles();                                // 3, frame 0 ends
  dma_and_two_idles();                                // frame 1 ends
  HEAP[0x1005] ^= 0xFF;                               // 4
  HEAP[0x3000] ^= 0xFF;
  FLUSH(DT_LINEAR + 0x1000, 0x20);
  CHECK(vb_wait(vb_done) == 0);                       // frame 2 ends
  HEAP[0x0800] ^= 0xFF;                               // 5
  CHECK(vb_wait(vb_done) == 0);                       // frame 3 ends
  PASS("capture_flush");
  for (;;) vb_wait(vb_done);                          // the next idle is the END
}
