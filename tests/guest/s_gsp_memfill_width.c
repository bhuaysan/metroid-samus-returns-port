// expect-stop: MemoryFill buffer 0 0x1f000000 to 0x1f000040 value 0x12345678 control 0x00000001
#include "memfill_test.h"
void test_main(void) {   // fill width 0 (16-bit), not the only width performed (2, 32-bit)
  dt_setup(1);
  mf_one(DT_VRAM, 0x12345678u, DT_VRAM + 0x40, 0x0001u);
  PASS("s_gsp_memfill_width");   // reaching this line is the failure
}
