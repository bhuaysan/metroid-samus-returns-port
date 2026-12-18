#include "transfer_test.h"

// GX command 4, TextureCopy, is acknowledged without being done here, as DisplayTransfer:
// neither buffer is read or written in the guest. Its completion queues PPF (id 4), the transfer
// engine's interrupt, when no guest thread can run (3dbrew "GSP Shared Memory",
// https://www.3dbrew.org/wiki/GSP_Shared_Memory, Interrupt Queue). The spans have no gap after
// their last line (3dbrew "GPU/External Registers",
// https://www.3dbrew.org/wiki/GPU/External_Registers, TextureCopy: "Gaps do not count towards the
// total size of the transfer"), so a copy that ends exactly at the end of VRAM, or of the linear
// memory committed, is accepted.
void test_main(void) {
  dt_setup(1);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  volatile uint32_t* mem = (volatile uint32_t*)DT_LINEAR;
  for (uint32_t i = 0; i < 0x800; ++i) mem[i] = 0x5A5AA5A5u ^ i;   // all 0x2000 bytes

  // With gaps (flags 0xC), VRAM to VRAM: 0x300 bytes, input lines of 0x50 bytes
  // with a gap of 0x10, output lines of 0x40 with a gap of 0x20 (0x460 bytes, the last line's
  // gap not counted), ending at the last byte of VRAM.
  tc_entry(0, DT_VRAM, DT_VRAM + 0x600000u - 0x460u, 0x300, TC_DIM(5, 1), TC_DIM(4, 2), 0xC);
  GSP_QUEUE[1] = 1;
  CHECK(gsp_trigger(dt_gsp) == 0);
  CHECK(t_cmd()[0] == 0x000C0040u && t_cmd()[1] == 0);   // header, result
  CHECK(GSP_QUEUE[0] == 1 && GSP_QUEUE[1] == 0);      // the GX queue is empty
  CHECK(VB_QUEUE[1] == 0 && vb_count == 0);           // PPF waits until no thread can run
  CHECK(vb_wait(vb_done) == 0);
  CHECK(vb_count == 1 && vb_seen[0] == 4);            // PPF, and no VBlank with it

  // Two in one request: contiguous (flags 8, gaps 0, the widths unused) inside the linear
  // memory, then with gaps from its last 0x390 bytes (input span) into VRAM.
  tc_entry(1, DT_LINEAR, DT_LINEAR + 0x1000, 0x40, TC_DIM(5, 0), TC_DIM(4, 0), 0x8);
  tc_entry(2, DT_LINEAR + 0x2000u - 0x390u, DT_VRAM, 0x300, TC_DIM(5, 1), TC_DIM(4, 2), 0xC);
  GSP_QUEUE[1] = 2;
  CHECK(gsp_trigger(dt_gsp) == 0 && t_cmd()[1] == 0);
  CHECK(GSP_QUEUE[0] == 3 && GSP_QUEUE[1] == 0 && VB_QUEUE[1] == 0);
  CHECK(vb_wait(vb_done) == 0);
  CHECK(vb_count == 3 && vb_seen[1] == 4 && vb_seen[2] == 4);   // both, in one go

  CHECK(vb_wait(vb_done) == 0);                       // nothing pending: the VBlank again
  CHECK(vb_count == 5 && vb_seen[3] == 2 && vb_seen[4] == 3);

  uint32_t same = 1;                                  // no copy wrote a byte
  for (uint32_t i = 0; i < 0x800; ++i) same &= mem[i] == (0x5A5AA5A5u ^ i);
  CHECK(same);
  PASS("gsp_texture_copy");
}
