// expect-stop: GetConfigInfoBlk2 buffer 0x1ff80000: read-only memory
#include "cfg_test.h"
// The configuration page is guest memory the game may only read, so guest_range_ok accepts it;
// the writable check stops the copy before it would fault.
void test_main(void) {
  cfg_get_block(cfg_session(), 0x00070001u, 1, 0x1FF80000u);
  PASS("s_cfg_buffer_config");   // reaching this line is the failure
}
