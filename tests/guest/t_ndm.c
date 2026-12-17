#include "ndm_test.h"

void test_main(void) {
  const uint32_t session = ndm_open_session();
  uint32_t* cmd = t_cmd();

  // SuspendScheduler: word 1 low byte 0 waits for completion (3dbrew "NDMU:SuspendScheduler",
  // https://www.3dbrew.org/wiki/NDMU:SuspendScheduler); the bits above the low byte are leftovers,
  // as in the ASSUMPTION in runtime/hle/ipc_ndm.cpp. The reply is the request header and result 0,
  // and cmd[2] stays untouched.
  cmd[2] = 0xA5A55A5Au;
  ndm_suspend_scheduler(session, 0xDEADBE00u);
  CHECK(cmd[0] == 0x00080040u);
  CHECK(cmd[1] == 0);
  CHECK(cmd[2] == 0xA5A55A5Au);

  // OverrideDefaultDaemons with all four DaemonMask bits (3dbrew "NDM Services",
  // https://www.3dbrew.org/wiki/NDM_Services): the reply keeps the header, sets result 0 and
  // writes no further word.
  cmd[2] = 0x5A5AA5A5u;
  ndm_override_default_daemons(session, 0x0Fu);
  CHECK(cmd[0] == 0x00140040u);
  CHECK(cmd[1] == 0);
  CHECK(cmd[2] == 0x5A5AA5A5u);

  // SuspendDaemons with the BOSS and NIM bits (0x02 and 0x04): success, no write past the result.
  cmd[2] = 0x12345678u;
  ndm_suspend_daemons(session, 0x06u);
  CHECK(cmd[0] == 0x00060040u);
  CHECK(cmd[1] == 0);
  CHECK(cmd[2] == 0x12345678u);

  PASS("ndm");
}
