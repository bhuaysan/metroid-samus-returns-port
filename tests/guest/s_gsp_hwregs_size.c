// expect-stop: WriteHWRegs offset 0x400400 size 0x84
#include "gsp_test.h"
// gsp::Gpu WriteHWRegs / WriteHWRegsWithMask (runtime/hle/ipc_gsp.cpp write_hw_regs).
// Size 0x84: the page allows at most 0x80.
static uint32_t w[32];
void test_main(void) {
  const uint32_t gsp = gsp_session();
  gsp_acquire(gsp, 0, 0, 0xFFFF8001u);
  gsp_hwregs(gsp, 0x400400u, 0x84, w, 0, GSP_DESC0(0x84), 0);
  PASS("s_gsp_hwregs_size");   // reaching this line is the failure
}
