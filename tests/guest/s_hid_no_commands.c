// expect-stop: service hid:USER command 0x00170000
#include "hid_test.h"
void test_main(void) {   // GetSoundVolume: not implemented here
  const uint32_t hid = hid_session();
  t_cmd()[0] = 0x00170000u;
  hid_send(hid);
  PASS("s_hid_no_commands");   // reaching this line is the failure
}
