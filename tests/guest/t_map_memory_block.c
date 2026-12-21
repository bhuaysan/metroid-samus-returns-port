#include "guest_test.h"

// svc 0x1F MapMemoryBlock maps the block gsp::Gpu hands out at 0x10000000, read-write for
// this process, DONTCARE for the other. The memory starts as zeros, and a handler accepts a
// pointer into it (guest_range_ok).
void test_main(void) {
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);                                 // ConnectToPort
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00050100u; cmd[1] = 0x3A707367u; cmd[2] = 0x7570473Au; cmd[3] = 8; cmd[4] = 0;
  struct Regs r = {{c.r[1], 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);                                 // GetServiceHandle("gsp::Gpu")
  const uint32_t gsp = cmd[3];
  struct Regs e = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x17, &e);                                 // CreateEvent
  cmd[0] = 0x00130042u; cmd[1] = 1; cmd[2] = 0; cmd[3] = e.r[1];
  struct Regs q = {{gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);                                 // RegisterInterruptRelayQueue
  CHECK(q.r[0] == 0 && cmd[1] == 0x2A07u);          // result: ipc_gsp.cpp kRelayFirstResult
  const uint32_t block = cmd[4];

  struct Regs m = {{block, 0x10000000u, 3, 0x10000000u, 0, 0}};
  svc_call(0x1F, &m);                                 // MapMemoryBlock
  CHECK(m.r[0] == 0);
  volatile uint32_t* shared = (volatile uint32_t*)0x10000000u;
  CHECK(shared[0] == 0 && shared[0x200] == 0 && shared[0x3FF] == 0);   // zeros, 0x1000 bytes
  char* name = (char*)0x10000FF8u;                    // the last 8 bytes of the block
  name[0] = 's'; name[1] = 'r'; name[2] = 'v'; name[3] = ':'; name[4] = 0;
  struct Regs p = {{0, (uint32_t)name, 0, 0, 0, 0}};
  svc_call(0x2D, &p);                                 // ConnectToPort reads the name there
  CHECK(p.r[0] == 0);
  PASS("map_memory_block");
}
