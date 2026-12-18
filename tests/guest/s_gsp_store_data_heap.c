// expect-stop: StoreDataCache 0x08000000+0x1000 process 0xffff8001
#include "gsp_test.h"
// Heap memory is guest memory, but not in the linear region 3dbrew "GSPGPU:StoreDataCache"
// (https://www.3dbrew.org/wiki/GSPGPU:StoreDataCache) requires.
void test_main(void) {
  struct Regs h = {{3, 0x08000000u, 0, 0x1000, 3, 0}};   // ControlMemory: commit heap
  svc_call(0x01, &h);
  const uint32_t gsp = gsp_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x001F0082u; cmd[1] = 0x08000000u; cmd[2] = 0x1000; cmd[3] = 0; cmd[4] = 0xFFFF8001u;
  struct Regs r = {{gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  PASS("s_gsp_store_data_heap");   // reaching this line is the failure
}
