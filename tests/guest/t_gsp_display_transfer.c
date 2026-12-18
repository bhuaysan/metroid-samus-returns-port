#include "transfer_test.h"

// GX command 3, DisplayTransfer, is acknowledged without being done: neither buffer is read or
// written. Its completion queues PPF (id 4) (3dbrew "GSP Shared Memory",
// https://www.3dbrew.org/wiki/GSP_Shared_Memory, Interrupt Queue): when no guest thread can run,
// the pending completions, and no VBlank, go into client 0's interrupt queue and the relay event
// is signalled; with none pending, the VBlank comes as before.
void test_main(void) {
  dt_setup(1);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  volatile uint32_t* mem = (volatile uint32_t*)DT_LINEAR;
  for (uint32_t i = 0; i < 0x800; ++i) mem[i] = 0x5A5AA5A5u ^ i;   // all 0x2000 bytes

  // Tiled RGBA8 in VRAM, cropped to half its width, to linear RGB8 (flags 0x1004: bit 2 crop,
  // input format 0, output format 1).
  dt_entry(0, DT_VRAM, DT_LINEAR, DT_DIM(128, 16), DT_DIM(64, 16), 0x1004);
  GSP_QUEUE[1] = 1;
  CHECK(gsp_trigger(dt_gsp) == 0);
  CHECK(t_cmd()[0] == 0x000C0040u && t_cmd()[1] == 0);   // header, result
  CHECK(GSP_QUEUE[0] == 1 && GSP_QUEUE[1] == 0);      // the GX queue is empty
  CHECK(VB_QUEUE[1] == 0 && vb_count == 0);           // PPF waits until no thread can run
  CHECK(vb_wait(vb_done) == 0);
  CHECK(vb_count == 1 && vb_seen[0] == 4);            // PPF, and no VBlank with it

  // Two in one request, with "skip PDC" set: the last 0x1000 bytes of VRAM, RGBA8 to RGBA8,
  // flipped (bit 0), to the last 0x1000 bytes of linear memory; then linear RGB565 to linear
  // RGBA4 (flags 0x4200).
  VB_QUEUE[3] = 1;
  dt_entry(1, DT_VRAM + 0x5FF000u, DT_LINEAR + 0x1000, DT_DIM(64, 16), DT_DIM(64, 16), 0x0001);
  dt_entry(2, DT_LINEAR, DT_LINEAR + 0x800, DT_DIM(64, 16), DT_DIM(64, 16), 0x4200);
  GSP_QUEUE[1] = 2;
  CHECK(gsp_trigger(dt_gsp) == 0 && t_cmd()[1] == 0);
  CHECK(GSP_QUEUE[0] == 3 && GSP_QUEUE[1] == 0 && VB_QUEUE[1] == 0);
  CHECK(vb_wait(vb_done) == 0);
  CHECK(vb_count == 3 && vb_seen[1] == 4 && vb_seen[2] == 4);   // both, in one go
  CHECK(VB_QUEUE[0] == 3 && VB_QUEUE[2] == 0 && VB_QUEUE[3] == 1);

  VB_QUEUE[3] = 0;                                    // nothing pending: the VBlank again
  CHECK(vb_wait(vb_done) == 0);
  CHECK(vb_count == 5 && vb_seen[3] == 2 && vb_seen[4] == 3);

  uint32_t same = 1;                                  // no transfer wrote a byte
  for (uint32_t i = 0; i < 0x800; ++i) same &= mem[i] == (0x5A5AA5A5u ^ i);
  CHECK(same);
  PASS("gsp_display_transfer");
}
