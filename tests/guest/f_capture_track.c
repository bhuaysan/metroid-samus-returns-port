// frames: 4
#include "cfg_test.h"
#include "dma_test.h"

// --capture finds the linear heap's changes by write tracking (capture.cpp: a page compared with
// the recording is write-protected, a write to it faults once and marks it for the next compare).
// Every way the heap is written must still reach the recording, checked by
// tests/capture-track-check.py, which replays the MEMORY records onto a model heap and compares
// it, at each of the four RequestDMAs, with the heap this program holds then:
//   frame 0: four pages written, one RequestDMA: everything new, every page protected after;
//   frame 1: each kind of writer once, each into a page protected at frame 0's compare:
//     0x0123  the program's own store (the fault path);
//     0x0FE0  0x40 bytes FSFile Read puts there, across the border of pages 0 and 1, both protected
//             (pread: the kernel writes, so both pages must lose their protection before the
//             call, or the read fails);
//     0x2201  the byte CFG's GetConfigInfoBlk2 copies there (a service's own store, memcpy);
//     0x4010  a page committed after the tracking began (never compared, never protected);
//   frame 2: a second store into page 0 (protected again by frame 1's compare) and the last
//     byte of the page committed in frame 1 (protected by frame 1's compare); the last byte of
//     page 0 and the first byte of page 4 with pages 1-3 untouched between them, so a run of
//     changed blocks must end at the page's end and not reach across the pages not compared;
//   frame 3: a RequestDMA with nothing changed: no heap bytes are recorded again.
// The program itself only has to run to its end; the checker is what can fail.
#define HEAP ((volatile uint8_t*)DT_LINEAR)
static const uint32_t path[3] = {0, 0, 0};

static void dma_and_two_idles(void) {
  dma_entry(GSP_QUEUE[0], DT_LINEAR, DT_VRAM + 0x100, 0x40, 0);
  GSP_QUEUE[1] = 1;
  CHECK(gsp_trigger(dt_gsp) == 0);
  CHECK(vb_wait(vb_done) == 0);                       // the idle that delivers the DMA's end
  CHECK(vb_wait(vb_done) == 0);                       // the idle that raises the VBlank pair
}

// The RomFS opened as s_fs_read_end.c opens it; the file handle.
static uint32_t romfs_open(void) {
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00050100u; cmd[1] = 0x553A7366u; cmd[2] = 0x00524553u; cmd[3] = 7; cmd[4] = 0;
  struct Regs r = {{c.r[1], 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  CHECK(r.r[0] == 0 && cmd[1] == 0);
  struct Regs q = {{cmd[3], 0, 0, 0, 0, 0}};
  cmd[0] = 0x08030204u; cmd[1] = 0; cmd[2] = 3; cmd[3] = 1; cmd[4] = 1; cmd[5] = 2; cmd[6] = 12;
  cmd[7] = 1; cmd[8] = 0; cmd[9] = 0x4802; cmd[10] = (uint32_t)path; cmd[11] = 0x30002;
  cmd[12] = (uint32_t)path;
  svc_call(0x32, &q);
  CHECK(q.r[0] == 0 && cmd[1] == 0);
  return cmd[3];
}

void test_main(void) {
  dt_setup(1);
  struct Regs l = {{0x10003, 0, 0, 0x2000, 3, 0}};    // two more pages of linear memory
  svc_call(0x01, &l);
  CHECK(l.r[0] == 0 && l.r[1] == DT_LINEAR + 0x2000);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  const uint32_t file = romfs_open();
  const uint32_t cfg = cfg_session();
  for (uint32_t i = 0; i < 0x4000; ++i) HEAP[i] = (uint8_t)(i * 7 + 1);
  dma_and_two_idles();                                // frame 0 ends
  HEAP[0x0123] = 0x5A;
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x080200C2u; cmd[1] = 0x200; cmd[2] = 0; cmd[3] = 0x40; cmd[4] = (0x40 << 4) | 0xC;
  cmd[5] = DT_LINEAR + 0x0FE0;
  struct Regs f = {{file, 0, 0, 0, 0, 0}};
  svc_call(0x32, &f);
  CHECK(f.r[0] == 0 && cmd[1] == 0 && cmd[2] == 0x40);
  CHECK(cfg_get_block(cfg, 0x000A0002u, 1, DT_LINEAR + 0x2201) == 0 && t_cmd()[1] == 0);
  CHECK(HEAP[0x2201] == 1);                           // "1 EN"
  struct Regs m = {{0x10003, 0, 0, 0x1000, 3, 0}};    // one more page
  svc_call(0x01, &m);
  CHECK(m.r[0] == 0 && m.r[1] == DT_LINEAR + 0x4000);
  HEAP[0x4010] = 0x33;
  dma_and_two_idles();                                // frame 1 ends
  HEAP[0x0124] = 0x6B;
  HEAP[0x4FFF] = 0x44;
  HEAP[0x0FFF] = 0x77;
  HEAP[0x4000] = 0x88;
  dma_and_two_idles();                                // frame 2 ends
  dma_and_two_idles();                                // frame 3 ends
  PASS("capture_track");
  for (;;) vb_wait(vb_done);                          // the next idle is the END
}
