// expect-stop: LoadComponent size 0x40 masks 0xfe 0xff descriptor 0x0000040a
#include "dsp_edge_test.h"
static uint8_t component[0x40] __attribute__((aligned(8)));
void test_main(void) {   // only the program mask 0xFF is answered; the rest is right
  dsp_load_raw(dsp_session(), sizeof component, 0xFE, 0xFF, (sizeof component << 4) | 0xA,
               (uint32_t)component);
  PASS("s_dsp_load_program_mask");   // reaching this line is the failure
}
