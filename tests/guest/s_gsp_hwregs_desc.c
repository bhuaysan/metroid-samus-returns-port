// expect-stop: WriteHWRegs offset 0x400400 size 0x4 descriptors 0x00020002
#include "gsp_test.h"
// gsp::Gpu WriteHWRegs / WriteHWRegsWithMask (runtime/hle/ipc_gsp.cpp write_hw_regs).
// A static buffer descriptor of 8 bytes for a 4-byte write.
static uint32_t w[32];
void test_main(void) {
  const uint32_t gsp = gsp_session();
  gsp_acquire(gsp, 0, 0, 0xFFFF8001u);
  gsp_hwregs(gsp, 0x400400u, 4, w, 0, GSP_DESC0(8), 0);
  PASS("s_gsp_hwregs_desc");   // reaching this line is the failure
}
