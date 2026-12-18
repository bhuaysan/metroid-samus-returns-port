// expect-stop: MemoryFill buffer 0 0x20000000 to 0x20000040 value 0x12345678 control 0x00000201
#include "memfill_test.h"
void test_main(void) {   // outside VRAM and linear memory (QTM is not modelled)
  dt_setup(1);
  mf_one(0x20000000u, 0x12345678u, 0x20000040u, MF_CONTROL);
  PASS("s_gsp_memfill_range");   // reaching this line is the failure
}
