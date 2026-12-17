// expect-stop: RegisterInterruptEvents interrupt 0 channel 2 handle
#include "guest_test.h"
void test_main(void) {   // interrupt 0 with a valid event: only interrupt 2 is answered
  static const char port[] = "srv:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00050100u; cmd[1] = 0x3A707364u; cmd[2] = 0x5053443Au; cmd[3] = 8; cmd[4] = 0;
  struct Regs r = {{c.r[1], 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  const uint32_t dsp = cmd[3];
  struct Regs e = {{0, 1, 0, 0, 0, 0}};
  svc_call(0x17, &e);                                 // CreateEvent, STICKY
  cmd[0] = 0x00150082u; cmd[1] = 0; cmd[2] = 2; cmd[3] = 0; cmd[4] = e.r[1];
  struct Regs q = {{dsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);
  PASS("s_dsp_interrupt_other");   // reaching this line is the failure
}
