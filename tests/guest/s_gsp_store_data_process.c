// expect-stop: StoreDataCache 0x30000000+0x1000 process 0x00000000
#include "gsp_test.h"
// Only the current process (0xFFFF8001) is answered.
void test_main(void) {
  struct Regs l = {{0x10003, 0, 0, 0x1000, 3, 0}};      // ControlMemory: commit linear
  svc_call(0x01, &l);
  const uint32_t gsp = gsp_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x001F0082u; cmd[1] = 0x30000000u; cmd[2] = 0x1000; cmd[3] = 0; cmd[4] = 0;
  struct Regs r = {{gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  PASS("s_gsp_store_data_process");   // reaching this line is the failure
}
