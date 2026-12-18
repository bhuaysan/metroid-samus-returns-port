// expect-stop: MemoryFill buffer 0 0x1f001000 to 0x1f001000 value 0x12345678 control 0x00000201
#include "memfill_test.h"
void test_main(void) {   // start equal to end
  dt_setup(1);
  mf_one(DT_VRAM + 0x1000, 0x12345678u, DT_VRAM + 0x1000, MF_CONTROL);
  PASS("s_gsp_memfill_order");   // reaching this line is the failure
}
