// expect-stop: LoadComponent size 0x0 masks 0xff 0xff descriptor 0x0000000a
#include "dsp_edge_test.h"
static uint8_t component[0x40] __attribute__((aligned(8)));
void test_main(void) {   // size 0 with the descriptor size 0 gives, (0 << 4) | 0xA
  dsp_load_raw(dsp_session(), 0, 0xFF, 0xFF, 0xA, (uint32_t)component);
  PASS("s_dsp_load_size0");   // reaching this line is the failure
}
