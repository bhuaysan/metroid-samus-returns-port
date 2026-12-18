// frames: 3
#include "dma_test.h"

// --capture DIR records what the program hands to the GPU. This program sends hand-written work
// in frames 0 and 1 and nothing after; tests/guest/run.sh runs it once without --capture (here:
// PASS, END after 3 frames) and twice with it, and tests/capture-check.py compares the recording,
// field by field, with what is sent here. Each range recorded from the linear heap is changed
// after it was sent, so a late copy is caught; the change is recorded before the next GX command
// that reads memory, with the bytes the guest holds then. VERTS is never flushed and rewritten
// between the two lists, so a recording that relied only on flushes would miss the change: the
// second list must see its second contents.
#define MEM ((volatile uint8_t*)DT_LINEAR)            // 0x2000 bytes: byte i is i * 7 + 1
#define LIST_A ((volatile uint32_t*)(DT_LINEAR + 0x100))
#define LIST_B ((volatile uint32_t*)(DT_LINEAR + 0x200))
#define VERTS ((volatile uint8_t*)(DT_LINEAR + 0x400))  // 0x3C bytes, never flushed
#define FBINFO ((volatile uint32_t*)0x10000200u)      // client 0's top and bottom info, 0x80 bytes

static volatile uint32_t pairs;                       // PDC1 entries the reader took
static uint32_t done;
static uint64_t stack[256];

static void reader(uint32_t arg) {                    // vb_reader, counting VBlank pairs
  (void)arg;
  for (;;) {
    vb_wait(vb_relay);
    while (VB_QUEUE[1] != 0) {
      const uint32_t i = VB_QUEUE[0];
      if (VB_QUEUE[0xC + i] == 3) pairs = pairs + 1;
      VB_QUEUE[0] = (uint8_t)(i + 1 == 0x34 ? 0 : i + 1);
      VB_QUEUE[1] = (uint8_t)(VB_QUEUE[1] - 1);
    }
    struct Regs s = {{done, 0, 0, 0, 0, 0}};
    svc_call(0x18, &s);                               // SignalEvent
  }
}

static void wait_pairs(uint32_t n) {                  // until the reader has taken pair n
  while (pairs < n) CHECK(vb_wait(done) == 0);
}

static uint32_t flush_data(uint32_t addr, uint32_t size) {   // FlushDataCache
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00080082u; cmd[1] = addr; cmd[2] = size; cmd[3] = 0; cmd[4] = 0xFFFF8001u;
  struct Regs r = {{dt_gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  return r.r[0];
}

static void entry(uint32_t n, uint32_t w0, uint32_t w1, uint32_t w2, uint32_t w3, uint32_t w4,
                  uint32_t w5, uint32_t w6, uint32_t w7) {
  volatile uint32_t* e = GSP_ENTRY(n);
  e[0] = w0; e[1] = w1; e[2] = w2; e[3] = w3; e[4] = w4; e[5] = w5; e[6] = w6; e[7] = w7;
}

void test_main(void) {
  dt_setup(1);
  done = gsp_new_event();
  struct Regs c = {{0x2F, (uint32_t)reader, 0, (uint32_t)(stack + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);                                 // CreateThread: it runs at once and waits
  CHECK(c.r[0] == 0);
  for (uint32_t i = 0; i < 0x2000; ++i) MEM[i] = (uint8_t)(i * 7 + 1);
  for (uint32_t i = 0; i < 32; ++i) FBINFO[i] = 0xFB000000u | i;
  LIST_A[0] = 0x00000001u; LIST_A[1] = 0x000F0080u;   // hand-written words GSP does not read
  LIST_A[2] = 0x12345678u; LIST_A[3] = 0x000F0010u;

  // Frame 0: a flush outside the queue, then four GX commands in one request.
  CHECK(flush_data(DT_LINEAR + 0x80, 0x21) == 0);     // an odd size: the record is padded
  MEM[0x80] = 0;                                      // after the flush: recorded at the next command
  entry(0, 0x01000100u, DT_LINEAR, DT_VRAM + 0x100, 0x40, 0, 0, 0, 1);              // RequestDMA
  entry(1, 0x01000105u, DT_LINEAR + 0x100, 0x10, DT_LINEAR + 0x40, 6, 0, 0, 0);     // FlushCacheRegions
  entry(2, 0x01000101u, DT_LINEAR + 0x100, 0x10, 0, 0, 0, 0, 1);                    // ProcessCommandList
  entry(3, 0x01000103u, DT_VRAM, DT_LINEAR + 0x1000, DT_DIM(64, 16), DT_DIM(64, 16), 0x1000, 0, 0);
  GSP_QUEUE[1] = 4;
  CHECK(gsp_trigger(dt_gsp) == 0 && t_cmd()[1] == 0);
  CHECK(GSP_QUEUE[0] == 4 && GSP_QUEUE[1] == 0);
  MEM[0] = 0; MEM[0x40] = 0; LIST_A[0] = 0xDEADu;     // after the request: recorded at frame 1
  wait_pairs(1);

  // Frame 1: new framebuffer info, VERTS rewritten without a flush, then a second list with
  // its flush, and a TextureCopy.
  for (uint32_t i = 0; i < 32; ++i) FBINFO[i] = 0xFB100000u | i;
  for (uint32_t i = 0; i < 0x3C; ++i) VERTS[i] = (uint8_t)(0xC0 + i);
  for (uint32_t i = 0; i < 8; ++i) LIST_B[i] = 0xB0000000u | i;
  entry(4, 0x01000105u, DT_LINEAR + 0x200, 0x20, 0, 0, 0, 0, 0);
  entry(5, 0x01000101u, DT_LINEAR + 0x200, 0x20, 0, 0, 0, 0, 0);
  // A TextureCopy with gaps (GSP Shared Memory): followed by the framebuffer info GSP loads.
  entry(6, 0x01000104u, DT_VRAM + 0x200, DT_LINEAR + 0x1800, 0x200, 1u << 16 | 2, 1u << 16 | 1,
        0xC, 0);
  GSP_QUEUE[1] = 3;
  CHECK(gsp_trigger(dt_gsp) == 0 && t_cmd()[1] == 0);
  CHECK(GSP_QUEUE[0] == 7 && GSP_QUEUE[1] == 0);
  LIST_B[0] = 0;
  wait_pairs(2);
  PASS("capture");
  for (;;) vb_wait(done);                             // frames 2 and 3 send nothing, then END
}
