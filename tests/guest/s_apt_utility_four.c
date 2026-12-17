// expect-stop: AppletUtility 4 input 0x4 output 0x1
#include "apt_test.h"
// SleepIfShellClosed with a 4-byte input of value 0: utility 4 takes 1 byte, and utility 7 is
// the one that takes 4.
static uint32_t input = 0;
void test_main(void) {
  const uint32_t apt = apt_session();
  apt_utility(apt, 4, 4, 1, (4u << 14) | 0x402, (uint32_t)&input, (1u << 14) | 2);
  PASS("s_apt_utility_four");   // reaching this line is the failure
}
