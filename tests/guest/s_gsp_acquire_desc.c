// expect-stop: AcquireRight flag 0x0 process 0xffff8001
#include "gsp_test.h"
// AcquireRight with descriptor 0x10 (not 0x0): only the descriptor check can stop it (the stop text does not name it).
void test_main(void) {
  const uint32_t gsp = gsp_session();
  gsp_acquire(gsp, 0, 0x10, 0xFFFF8001u);
  PASS("s_gsp_acquire_desc");   // reaching this line is the failure
}
