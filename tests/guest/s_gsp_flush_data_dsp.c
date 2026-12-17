// expect-stop: FlushDataCache 0x1ff00000+0x1000 process 0xffff8001
#include "dsp_test.h"
#include "gsp_test.h"
// DSP memory is guest memory above the linear region (mapped by LoadComponent): not answered.
void test_main(void) {
  uint32_t event;
  dsp_ready(&event);
  const uint32_t gsp = gsp_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00080082u; cmd[1] = 0x1FF00000u; cmd[2] = 0x1000; cmd[3] = 0; cmd[4] = 0xFFFF8001u;
  struct Regs r = {{gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  PASS("s_gsp_flush_data_dsp");   // reaching this line is the failure
}
