// expect-stop: AppletUtility 4 value 0x00000001
#include "apt_test.h"
// SleepIfShellClosed with input 1: the game sends only 0.
static uint32_t input = 1;
void test_main(void) {
  const uint32_t apt = apt_session();
  apt_utility(apt, 4, 1, 1, (1u << 14) | 0x402, (uint32_t)&input, (1u << 14) | 2);
  PASS("s_apt_utility_value4");   // reaching this line is the failure
}
