// expect-stop: RegisterInterruptEvents interrupt 2 channel 2 handle
#include "dsp_edge_test.h"
void test_main(void) {   // a valid handle that is an address arbiter, not an event
  const uint32_t dsp = dsp_session();
  struct Regs m = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x21, &m);                                 // CreateAddressArbiter
  CHECK(m.r[0] == 0 && m.r[1] != 0);
  dsp_register_raw(dsp, 2, 2, 0, m.r[1]);
  PASS("s_dsp_register_kind");   // reaching this line is the failure
}
