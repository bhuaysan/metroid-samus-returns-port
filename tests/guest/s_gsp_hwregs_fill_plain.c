// expect-stop: WriteHWRegs register 0x1ef0002c starts a memory fill
#include "gsp_test.h"
// gsp::Gpu WriteHWRegs / WriteHWRegsWithMask (runtime/hle/ipc_gsp.cpp write_hw_regs).
// Value 1 to Memory Fill 2's control word sets bit 0, which starts a fill.
static uint32_t w[32];
void test_main(void) {
  const uint32_t gsp = gsp_session();
  gsp_acquire(gsp, 0, 0, 0xFFFF8001u);
  w[0] = 1;
  gsp_hwregs(gsp, 0x40002Cu, 4, w, 0, GSP_DESC0(4), 0);
  PASS("s_gsp_hwregs_fill_plain");   // reaching this line is the failure
}
