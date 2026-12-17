// expect-stop: service ndm:u command 0x00090000
#include "ndm_test.h"
void test_main(void) {
  const uint32_t session = ndm_open_session();
  ndm_request(session, 0x00090000u, 0);  // ResumeScheduler, not implemented
  PASS("s_ndm_no_commands");             // reaching this line is the failure
}
