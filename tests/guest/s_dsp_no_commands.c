// expect-stop: service dsp::DSP command 0x00080000
#include "guest_test.h"
void test_main(void) {
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00050100u; cmd[1] = 0x3A707364u; cmd[2] = 0x5053443Au; cmd[3] = 8; cmd[4] = 0;
  struct Regs r = {{c.r[1], 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  const uint32_t dsp = cmd[3];                        // read the reply before reusing cmd[]
  cmd[0] = 0x00080000u;                               // GetSemaphore: not answered
  struct Regs q = {{dsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);
  PASS("s_dsp_no_commands");     // reaching this line is the failure
}
