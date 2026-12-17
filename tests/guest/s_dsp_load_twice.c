// expect-stop: LoadComponent twice
#include "dsp_edge_test.h"
static uint8_t component[0x40] __attribute__((aligned(8)));
void test_main(void) {   // the component is loaded once; a second request is not answered
  uint32_t event;
  const uint32_t dsp = dsp_ready(&event);             // its LoadComponent is the first
  dsp_load_raw(dsp, sizeof component, 0xFF, 0xFF, (sizeof component << 4) | 0xA,
               (uint32_t)component);
  PASS("s_dsp_load_twice");   // reaching this line is the failure
}
