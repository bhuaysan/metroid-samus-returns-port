// expect-stop: GetIPCHandles twice
#include "hid_test.h"
void test_main(void) {   // a second block and five more events are not made
  const uint32_t hid = hid_session();
  hid_ipc_handles(hid);
  hid_ipc_handles(hid);
  PASS("s_hid_handles_twice");   // reaching this line is the failure
}
