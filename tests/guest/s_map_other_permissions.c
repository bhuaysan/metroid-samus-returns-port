// expect-stop: MapMemoryBlock permissions 0x3 0x00000003
#include "gsp_test.h"
// Own permissions read-write but the other process's not DONTCARE: only the second permission test can stop it.
void test_main(void) {
  const uint32_t block = gsp_register(gsp_session(), 1, 0, gsp_new_event());
  struct Regs m = {{block, 0x10000000u, 3, 3, 0, 0}};
  svc_call(0x1F, &m);
  PASS("s_map_other_permissions");   // reaching this line is the failure
}
