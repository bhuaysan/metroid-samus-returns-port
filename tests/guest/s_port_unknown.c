// expect-stop: ConnectToPort 'abc:'
#include "guest_test.h"
void test_main(void) {
  static const char port[] = "abc:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);
  PASS("s_port_unknown");        // reaching this line is the failure
}
