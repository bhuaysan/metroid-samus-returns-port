// expect-stop: MapMemoryBlock permissions 0x3 0x10000000
#include "hid_test.h"
void test_main(void) {   // the HID block read-write: the block is read-only
  const uint32_t hid = hid_session();
  hid_ipc_handles(hid);
  hid_map(t_cmd()[3], 3);
  PASS("s_hid_map_write");   // reaching this line is the failure
}
