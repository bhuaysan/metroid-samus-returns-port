// expect-stop: AppletUtility 7 input 0x4 output 0x2
#include "apt_test.h"
// UnlockTransition(0x14) with output size 2 and its matching descriptor: only the output size
// can stop it.
static uint32_t input = 0x14;
void test_main(void) {
  const uint32_t apt = apt_session();
  apt_utility(apt, 7, 4, 2, (4u << 14) | 0x402, (uint32_t)&input, (2u << 14) | 2);
  PASS("s_apt_utility_outsize");   // reaching this line is the failure
}
