// expect-stop: WriteHWRegs register 0x1ef00600
#include "gsp_test.h"
// gsp::Gpu WriteHWRegs / WriteHWRegsWithMask (runtime/hle/ipc_gsp.cpp write_hw_regs).
// Offset 0x400600, just past the bottom screen's framebuffer setup, is not accepted.
static uint32_t w[32];
void test_main(void) {
  const uint32_t gsp = gsp_session();
  gsp_acquire(gsp, 0, 0, 0xFFFF8001u);
  gsp_hwregs(gsp, 0x400600u, 4, w, 0, GSP_DESC0(4), 0);
  PASS("s_gsp_hwregs_register");   // reaching this line is the failure
}
