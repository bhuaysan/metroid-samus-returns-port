// expect-stop: nfc:u Initialize type 3
#include "nfc_test.h"
void test_main(void) {
  const uint32_t session = nfc_open_session();
  nfc_request(session, 0x00010040u, 3);
  PASS("s_nfc_type");  // reaching this line is the failure
}
