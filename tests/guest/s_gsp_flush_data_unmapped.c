// expect-stop: FlushDataCache 0x30000000+0x1000 process 0xffff8001
#include "gsp_test.h"
// The linear region, but nothing is committed there yet: not guest memory.
void test_main(void) {
  const uint32_t gsp = gsp_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00080082u; cmd[1] = 0x30000000u; cmd[2] = 0x1000; cmd[3] = 0; cmd[4] = 0xFFFF8001u;
  struct Regs r = {{gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  PASS("s_gsp_flush_data_unmapped");   // reaching this line is the failure
}
