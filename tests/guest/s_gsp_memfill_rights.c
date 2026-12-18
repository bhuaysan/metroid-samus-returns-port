// expect-stop: MemoryFill without the rendering rights
#include "memfill_test.h"
void test_main(void) {   // no AcquireRight
  dt_setup(0);
  mf_one(DT_VRAM, 0x12345678u, DT_VRAM + 0x40, MF_CONTROL);
  PASS("s_gsp_memfill_rights");   // reaching this line is the failure
}
