// expect-stop: MemoryFill buffer 0 0x1f000000 to 0x1f000040 value 0x12345678 control 0x00000200
#include "memfill_test.h"
void test_main(void) {   // control has width 2 but not the start bit 0
  dt_setup(1);
  mf_one(DT_VRAM, 0x12345678u, DT_VRAM + 0x40, 0x0200u);
  PASS("s_gsp_memfill_control");   // reaching this line is the failure
}
