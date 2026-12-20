// expect-stop: WriteHWRegs without the rendering rights
#include "gsp_test.h"
// gsp::Gpu WriteHWRegs / WriteHWRegsWithMask (runtime/hle/ipc_gsp.cpp write_hw_regs).
// Without AcquireRight: "GSP Services" lists the rights as required.
static uint32_t w[32];
void test_main(void) {
  const uint32_t gsp = gsp_session();
  gsp_hwregs(gsp, 0x400400u, 4, w, 0, GSP_DESC0(4), 0);
  PASS("s_gsp_hwregs_rights");   // reaching this line is the failure
}
