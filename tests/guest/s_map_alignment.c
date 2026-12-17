// expect-stop: MapMemoryBlock at 0x10000800+0x00001000
#include "gsp_test.h"
// The block mapped at a half-page address inside the shared window: only the alignment test gives this stop (mmap would fail with another text).
void test_main(void) {
  const uint32_t block = gsp_register(gsp_session(), 1, 0, gsp_new_event());
  struct Regs m = {{block, 0x10000800u, 3, 0x10000000u, 0, 0}};
  svc_call(0x1F, &m);
  PASS("s_map_alignment");   // reaching this line is the failure
}
