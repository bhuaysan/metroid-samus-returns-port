// expect-stop: AppletUtility 7 input 0x4 output 0x1
#include "apt_test.h"
// UnlockTransition(0x14), output descriptor for 2 bytes while the size says 1: only that word can
// stop it (the stop text does not name it).
static uint32_t input = 0x14;
void test_main(void) {
  const uint32_t apt = apt_session();
  apt_utility(apt, 7, 4, 1, (4u << 14) | 0x402, (uint32_t)&input, (2u << 14) | 2);
  PASS("s_apt_utility_outdesc");   // reaching this line is the failure
}
