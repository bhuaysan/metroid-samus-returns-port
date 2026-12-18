// expect-stop: FlushDataCache 0x30002ff8+0x10 process 0xffff8001
#include "gsp_test.h"
// A buffer that starts inside a linear commit and runs past its end: the size half of the check.
static uint32_t flush(uint32_t gsp, uint32_t addr, uint32_t size) {
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00080082u; cmd[1] = addr; cmd[2] = size; cmd[3] = 0; cmd[4] = 0xFFFF8001u;
  struct Regs r = {{gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  return r.r[0];
}
void test_main(void) {
  struct Regs l = {{0x10003, 0, 0, 0x3000, 3, 0}};    // ControlMemory: commit linear memory
  svc_call(0x01, &l);
  CHECK(l.r[0] == 0 && l.r[1] == 0x30000000u);        // the commit is 0x30000000-0x30002FFF
  const uint32_t gsp = gsp_session();
  CHECK(flush(gsp, 0x30002FF0u, 0x10) == 0);          // up to its last byte: answered
  flush(gsp, 0x30002FF8u, 0x10);                      // eight bytes inside, eight past
  PASS("s_gsp_flush_data_overrun");   // reaching this line is the failure
}
