#include "guest_test.h"

// ConnectToPort with a 12-character name and no zero in the first 12 bytes names no port and
// returns 0xD88007FA, the result for a port name that matches no port (3dbrew "SVC", kernel
// error-codes). The handler must read at most 12 bytes and must not stop or make a session.
void test_main(void) {
  static const char port[12] = {'a','b','c','d','e','f','g','h','i','j','k','l'};  // no zero at all
  struct Regs c = {{0, (uint32_t)port, 0, 0, 0, 0}};
  svc_call(0x2D, &c);
  CHECK(c.r[0] == 0xD88007FAu);
  PASS("port_name_12");
}
