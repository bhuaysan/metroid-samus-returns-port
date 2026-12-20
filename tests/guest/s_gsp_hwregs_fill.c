// expect-stop: WriteHWRegsWithMask register 0x1ef0001c starts a memory fill
#include "gsp_test.h"
// gsp::Gpu WriteHWRegs / WriteHWRegsWithMask (runtime/hle/ipc_gsp.cpp write_hw_regs).
// Data 1 with mask 1 to Memory Fill 1's control word sets bit 0, which starts a fill.
static uint32_t w[32], m[32];
void test_main(void) {
  const uint32_t gsp = gsp_session();
  gsp_acquire(gsp, 0, 0, 0xFFFF8001u);
  m[0] = 1;
  w[0] = 1;
  gsp_hwregs(gsp, 0x40001Cu, 4, w, m, GSP_DESC0(4), GSP_DESC1(4));
  PASS("s_gsp_hwregs_fill");   // reaching this line is the failure
}
