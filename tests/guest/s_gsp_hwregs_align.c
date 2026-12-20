// expect-stop: WriteHWRegs offset 0x400402 size 0x4
#include "gsp_test.h"
// gsp::Gpu WriteHWRegs / WriteHWRegsWithMask (runtime/hle/ipc_gsp.cpp write_hw_regs).
// Offset 0x400402: the page requires a word-aligned register address.
static uint32_t w[32];
void test_main(void) {
  const uint32_t gsp = gsp_session();
  gsp_acquire(gsp, 0, 0, 0xFFFF8001u);
  gsp_hwregs(gsp, 0x400402u, 4, w, 0, GSP_DESC0(4), 0);
  PASS("s_gsp_hwregs_align");   // reaching this line is the failure
}
