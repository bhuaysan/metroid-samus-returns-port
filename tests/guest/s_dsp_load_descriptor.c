// expect-stop: LoadComponent size 0x40 masks 0xff 0xff descriptor 0x0000040c
#include "dsp_edge_test.h"
static uint8_t component[0x40] __attribute__((aligned(8)));
void test_main(void) {   // not (size << 4) | 0xA; the size and the masks are right
  dsp_load_raw(dsp_session(), sizeof component, 0xFF, 0xFF, (sizeof component << 4) | 0xC,
               (uint32_t)component);
  PASS("s_dsp_load_descriptor");   // reaching this line is the failure
}
