// expect-stop: MapMemoryBlock at 0x14000000+0x00001000
#include "gsp_test.h"
// The block at the first address past the shared window: only the upper bound (end - size) can stop it.
void test_main(void) {
  const uint32_t block = gsp_register(gsp_session(), 1, 0, gsp_new_event());
  struct Regs m = {{block, 0x14000000u, 3, 0x10000000u, 0, 0}};
  svc_call(0x1F, &m);
  PASS("s_map_end");   // reaching this line is the failure
}
