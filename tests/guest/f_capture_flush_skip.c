// frames: 3
#include "dma_test.h"

// A flush outside a GX command skips the linear-heap pages that the write tracking holds as
// guarded (capture.cpp): they equal what the recording holds (issue #260). The records must be
// those of a compare of the whole flushed range, over guarded, dirty, never-compared, freed and
// re-written pages, with unaligned ends. tests/capture-flush-skip-check.py computes them that way
// from a model of this program and, with --measure 1, counts the pages each frame's flushes
// compared. The commits, above dt_setup's two pages: B, 32 pages; F, one page, freed in frame 1;
// C, two pages, committed after frame 0's compare.
//
// A write to a guarded page also unguards up to 8 guarded pages after it, so the writes below
// leave B's pages 0, 1, 11-19 and 29-31 guarded.
#define B (DT_LINEAR + 0x2000u)
#define F (B + 0x20000u)
#define C (F + 0x1000u)
#define B_SIZE 0x20000u
#define AT(addr) (*(volatile uint8_t*)(addr))

static void flush(uint32_t addr, uint32_t size) {
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00080082u; cmd[1] = addr; cmd[2] = size; cmd[3] = 0; cmd[4] = 0xFFFF8001u;
  struct Regs r = {{dt_gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);                                 // SendSyncRequest
  CHECK(r.r[0] == 0 && cmd[1] == 0);
}

static void commit(uint32_t at, uint32_t size) {
  struct Regs l = {{0x10003, 0, 0, size, 3, 0}};
  svc_call(0x01, &l);
  CHECK(l.r[0] == 0 && l.r[1] == at);
}

static void dma_and_two_idles(void) {
  dma_entry(GSP_QUEUE[0], DT_LINEAR, DT_VRAM + 0x100, 0x40, 0);
  GSP_QUEUE[1] = 1;
  CHECK(gsp_trigger(dt_gsp) == 0);
  CHECK(vb_wait(vb_done) == 0);                       // the idle that delivers the DMA's end
  CHECK(vb_wait(vb_done) == 0);                       // the idle that raises the VBlank pair
}

void test_main(void) {
  dt_setup(1);
  commit(B, B_SIZE);
  commit(F, 0x1000);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  // Frame 0: nothing is compared yet, so the flush compares all of B; the RequestDMA's compare
  // then guards every page.
  for (uint32_t i = 0; i < B_SIZE; ++i) AT(B + i) = (uint8_t)(i * 7 + 1);
  AT(F + 5) = 0x55;
  flush(B, B_SIZE);
  dma_and_two_idles();
  // Frame 1: all of B guarded.
  flush(B + 0x13, B_SIZE - 0x13 - 0x1F);              // no page compared
  AT(B + 0x2000) ^= 0xFF;                             // pages 2-10 dirty
  AT(B + 0x14000) = AT(B + 0x14000);                  // pages 20-28 dirty, page 20 still equal
  AT(B + 0x16005) ^= 0xFF;                            // page 22
  flush(B + 0x13, B_SIZE - 0x13 - 0x1F);              // 18 pages compared
  AT(B + 0x2001) ^= 0xFF;
  flush(B + 0x0FF0, 0x20);                            // guarded to guarded: none
  flush(B + 0x1FF0, 0x41);                            // guarded page 1 into dirty page 2: one
  AT(B + 0xAFFF) ^= 0xFF;
  flush(B + 0xAFF0, 0x25);                            // dirty page 10 into guarded page 11: one
  struct Regs f = {{0x10001, F, 0, 0x1000, 0, 0}};    // ControlMemory free
  svc_call(0x01, &f);
  CHECK(f.r[0] == 0);
  commit(C, 0x2000);                                  // never compared
  AT(C + 0x20) = 1;
  AT(C + 0x1FE1) = 2;
  flush(C + 0x11, 0x2000 - 0x22);                     // two pages
  AT(B + 0x18007) ^= 0xFF;                            // not flushed: the compare records it
  dma_and_two_idles();
  // Frame 2: guarded again; one write after it.
  flush(B, B_SIZE);                                   // no page compared
  AT(B + 0x21) ^= 0xFF;                               // pages 0-8 dirty
  AT(C + 0x40) = 3;
  flush(B + 1, B_SIZE - 2);                           // 9 pages
  flush(C, 0x2000);                                   // two: the fault on page 0 took page 1 with it
  dma_and_two_idles();
  PASS("capture_flush_skip");
  for (;;) vb_wait(vb_done);                          // the next idle is the END
}
