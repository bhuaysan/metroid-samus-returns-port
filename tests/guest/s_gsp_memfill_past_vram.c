// expect-stop: MemoryFill buffer 0 0x1f5fffc0 to 0x1f600040 value 0x12345678 control 0x00000201
#include "memfill_test.h"
void test_main(void) {   // the end runs past 0x1F600000
  dt_setup(1);
  mf_one(DT_VRAM + 0x5FFFC0u, 0x12345678u, DT_VRAM + 0x600040u, MF_CONTROL);
  PASS("s_gsp_memfill_past_vram");   // reaching this line is the failure
}
