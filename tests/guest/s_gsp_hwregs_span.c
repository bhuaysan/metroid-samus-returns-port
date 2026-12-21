// expect-stop: WriteHWRegs register 0x1ef00600
#include "gsp_test.h"
// gsp::Gpu WriteHWRegs / WriteHWRegsWithMask (runtime/hle/ipc_gsp.cpp write_hw_regs).
// Two words from 0x4005FC: the second is past the framebuffer setup.
static uint32_t w[32];
void test_main(void) {
  const uint32_t gsp = gsp_session();
  gsp_acquire(gsp, 0, 0, 0xFFFF8001u);
  gsp_hwregs(gsp, 0x4005FCu, 8, w, 0, GSP_DESC0(8), 0);
  PASS("s_gsp_hwregs_span");   // reaching this line is the failure
}
