// expect-stop: SaveVramSysArea without the rendering rights
#include "gsp_test.h"
// SaveVramSysArea needs the rendering rights; without them the request stops.
void test_main(void) {
  const uint32_t gsp = gsp_mapped(0);
  t_cmd()[0] = 0x00190000u;
  struct Regs q = {{gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);
  PASS("s_gsp_save_vram_noright");   // reaching this line is the failure
}
