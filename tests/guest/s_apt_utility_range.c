// expect-stop: AppletUtility input at 0x00000010: not guest memory
#include "apt_test.h"
// UnlockTransition with an input pointer outside guest memory; without the range test the
// handler reads address 0x10 and the host crashes.
void test_main(void) {
  const uint32_t apt = apt_session();
  apt_utility(apt, 7, 4, 1, (4u << 14) | 0x402, 0x10, (1u << 14) | 2);
  PASS("s_apt_utility_range");   // reaching this line is the failure
}
