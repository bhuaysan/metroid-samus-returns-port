// expect-stop: service nfc:u command 0x00050040
#include "nfc_test.h"
void test_main(void) {
  const uint32_t session = nfc_open_session();
  // StartTagScanning (3dbrew "NFC Services", https://www.3dbrew.org/wiki/NFC_Services): the game
  // does not come to it without an adapter.
  nfc_request(session, 0x00050040u, 0);
  PASS("s_nfc_command");  // reaching this line is the failure
}
