// expect-stop: DisplayTransfer without the rendering rights
#include "transfer_test.h"
void test_main(void) {   // no rendering rights: PPF would not be sent to this process
  dt_setup(0);
  dt_one(DT_VRAM, DT_LINEAR, DT_DIM(64, 16), DT_DIM(64, 16), 0x1000);
  PASS("s_gsp_transfer_rights");   // reaching this line is the failure
}
