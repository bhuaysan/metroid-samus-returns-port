// expect-stop: SetAxiConfigQoSMode 0x00010000
#include "gsp_test.h"
// gsp::Gpu SetAxiConfigQoSMode (3dbrew "GSPGPU:SetAxiConfigQoSMode",
// https://www.3dbrew.org/wiki/GSPGPU:SetAxiConfigQoSMode): word 1 has tidemark in bits 2-0 and
// access control in bits 15-8. Bit 16 is outside those fields and stops by name.
void test_main(void) {
  const uint32_t gsp = gsp_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00100040u; cmd[1] = 0x00010000u;
  struct Regs r = {{gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  PASS("s_gsp_axi_bits");   // reaching this line is the failure
}
