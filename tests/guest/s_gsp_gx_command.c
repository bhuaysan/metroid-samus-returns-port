// expect-stop: TriggerCmdReqQueue GX command 0x00000002
#include "guest_test.h"
static uint32_t gsp_mapped(void) {   // gsp::Gpu with rights and its shared memory at 0x10000000
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00050100u; cmd[1] = 0x3A707367u; cmd[2] = 0x7570473Au; cmd[3] = 8; cmd[4] = 0;
  struct Regs r = {{c.r[1], 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  const uint32_t gsp = cmd[3];
  cmd[0] = 0x00160042u; cmd[1] = 0; cmd[2] = 0; cmd[3] = 0xFFFF8001u;
  struct Regs a = {{gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &a);
  struct Regs e = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x17, &e);
  cmd[0] = 0x00130042u; cmd[1] = 1; cmd[2] = 0; cmd[3] = e.r[1];
  struct Regs q = {{gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);
  struct Regs m = {{cmd[4], 0x10000000u, 3, 0x10000000u, 0, 0}};
  svc_call(0x1F, &m);
  return gsp;
}

void test_main(void) {   // MemoryFill: not run
  const uint32_t gsp = gsp_mapped();
  volatile uint32_t* entry = (volatile uint32_t*)0x10000820u;   // entry 0 of client 0
  entry[0] = 2; entry[1] = 0x10000000u; entry[2] = 0x10; entry[3] = 0; entry[4] = 0;
  *(volatile uint8_t*)0x10000801u = 1;                // count 1
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x000C0000u;                               // TriggerCmdReqQueue
  struct Regs t = {{gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &t);
  PASS("s_gsp_gx_command");   // reaching this line is the failure
}
