// expect-stop: MapMemoryBlock permissions 0x1 0x10000000
#include "guest_test.h"
static uint32_t gsp_block(void) {   // the block gsp::Gpu RegisterInterruptRelayQueue hands out
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00050100u; cmd[1] = 0x3A707367u; cmd[2] = 0x7570473Au; cmd[3] = 8; cmd[4] = 0;
  struct Regs r = {{c.r[1], 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  const uint32_t gsp = cmd[3];
  struct Regs e = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x17, &e);
  cmd[0] = 0x00130042u; cmd[1] = 1; cmd[2] = 0; cmd[3] = e.r[1];
  struct Regs q = {{gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);
  return cmd[4];
}

void test_main(void) {
  struct Regs m = {{gsp_block(), 0x10000000u, 1, 0x10000000u, 0, 0}};
  svc_call(0x1F, &m);                                 // read-only: not the block's permissions
  PASS("s_map_permissions");    // reaching this line is the failure
}
