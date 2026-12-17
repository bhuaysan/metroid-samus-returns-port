// expect-stop: ConnectToPort 'abc:'
#include "guest_test.h"
// The STOP line must end its quoted name right after the name. The expect-stop text above
// includes the closing quote, so any stack bytes printed after "abc:" make this test fail.
void test_main(void) {
  static const char port[] = "abc:";
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);
  PASS("s_port_name_end");        // reaching this line is the failure
}
