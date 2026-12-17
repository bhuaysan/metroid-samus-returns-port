#include "guest_test.h"

// ConnectToPort with a port-name pointer outside guest memory returns 0xE0E01BF5, the result
// for an invalid address (3dbrew "SVC", kernel error-codes). It must not stop or make a session.
void test_main(void) {
  struct Regs c = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x2D, &c);
  CHECK(c.r[0] == 0xE0E01BF5u);
  PASS("port_name_unreadable");
}
