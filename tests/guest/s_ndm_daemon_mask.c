// expect-stop: ndm:u OverrideDefaultDaemons mask 0x00000010
#include "ndm_test.h"
void test_main(void) {
  const uint32_t session = ndm_open_session();
  // Bit 4 is outside the four DaemonMask bits (3dbrew "NDM Services",
  // https://www.3dbrew.org/wiki/NDM_Services).
  ndm_override_default_daemons(session, 0x10u);
  PASS("s_ndm_daemon_mask");  // reaching this line is the failure
}
