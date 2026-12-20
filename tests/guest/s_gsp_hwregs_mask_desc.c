// expect-stop: WriteHWRegsWithMask offset 0x400054 size 0x4 descriptors 0x00010002 0x00010002
#include "gsp_test.h"
// gsp::Gpu WriteHWRegs / WriteHWRegsWithMask (runtime/hle/ipc_gsp.cpp write_hw_regs).
// The mask sent with the descriptor of static buffer 0 instead of 1.
static uint32_t w[32], m[32];
void test_main(void) {
  const uint32_t gsp = gsp_session();
  gsp_acquire(gsp, 0, 0, 0xFFFF8001u);
  gsp_hwregs(gsp, 0x400054u, 4, w, m, GSP_DESC0(4), GSP_DESC0(4));
  PASS("s_gsp_hwregs_mask_desc");   // reaching this line is the failure
}
