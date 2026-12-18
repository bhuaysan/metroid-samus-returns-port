#include "transfer_test.h"

// A DisplayTransfer with a 2x1 or 2x2 downscale (flags bits 24-25) is acknowledged like any
// other: input and output dimensions the same, result 0, the GX queue empty, one PPF per
// transfer when no thread can run, no byte of either buffer written (3dbrew "GPU/External
// Registers", https://www.3dbrew.org/wiki/GPU/External_Registers, Transfer flags). And
// gsp::Gpu SetLcdForceBlack answers result 0 for either flag, whatever the word's other bytes
// hold (the ASSUMPTION in runtime/hle/ipc_gsp.cpp).
void test_main(void) {
  dt_setup(1);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  volatile uint32_t* mem = (volatile uint32_t*)DT_LINEAR;
  for (uint32_t i = 0; i < 0x800; ++i) mem[i] = 0x5A5AA5A5u ^ i;

  // RGBA8 to RGB8, 2x1 (flags 0x01001000); then RGBA8 to RGBA8, 2x2.
  dt_entry(0, DT_VRAM, DT_LINEAR, DT_DIM(64, 32), DT_DIM(64, 32), 0x01001000);
  dt_entry(1, DT_VRAM, DT_LINEAR + 0x1000, DT_DIM(64, 16), DT_DIM(64, 16), 0x02000000);
  GSP_QUEUE[1] = 2;
  CHECK(gsp_trigger(dt_gsp) == 0 && t_cmd()[1] == 0);
  CHECK(GSP_QUEUE[0] == 2 && GSP_QUEUE[1] == 0);
  CHECK(vb_wait(vb_done) == 0);
  CHECK(vb_count == 2 && vb_seen[0] == 4 && vb_seen[1] == 4);

  uint32_t* cmd = t_cmd();
  cmd[0] = 0x000B0040u; cmd[1] = 0xC8804500u;         // flag 0 in the low byte
  struct Regs r = {{dt_gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  CHECK(r.r[0] == 0 && cmd[0] == 0x000B0040u && cmd[1] == 0);
  cmd[0] = 0x000B0040u; cmd[1] = 1;                   // black fill on
  struct Regs s = {{dt_gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &s);
  CHECK(s.r[0] == 0 && cmd[0] == 0x000B0040u && cmd[1] == 0);

  uint32_t same = 1;
  for (uint32_t i = 0; i < 0x800; ++i) same &= mem[i] == (0x5A5AA5A5u ^ i);
  CHECK(same);
  PASS("gsp_downscale");
}
