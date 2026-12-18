// expect-stop: SetSemaphoreMask 0x2001
#include "dsp_edge_test.h"
void test_main(void) {   // only 0x2000 is answered; the halfword 0x2001 is not
  const uint32_t dsp = dsp_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00170040u; cmd[1] = 0x2001;
  dsp_send(dsp);
  PASS("s_dsp_semaphore_mask");   // reaching this line is the failure
}
