// expect-stop: MemoryFill buffer 0 0x1f000004 to 0x1f000040 value 0x12345678 control 0x00000201
#include "memfill_test.h"
void test_main(void) {   // start not aligned to 8 bytes
  dt_setup(1);
  mf_one(DT_VRAM + 4, 0x12345678u, DT_VRAM + 0x40, MF_CONTROL);
  PASS("s_gsp_memfill_align");   // reaching this line is the failure
}
