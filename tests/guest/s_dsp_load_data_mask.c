// expect-stop: LoadComponent size 0x40 masks 0xff 0x1ff descriptor 0x0000040a
#include "dsp_edge_test.h"
static uint8_t component[0x40] __attribute__((aligned(8)));
void test_main(void) {   // only the data mask 0xFF is answered (its low halfword is compared)
  dsp_load_raw(dsp_session(), sizeof component, 0xFF, 0x1FF, (sizeof component << 4) | 0xA,
               (uint32_t)component);
  PASS("s_dsp_load_data_mask");   // reaching this line is the failure
}
