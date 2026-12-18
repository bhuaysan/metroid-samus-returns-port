// expect-stop: ReplySleepQuery 0 to a sleep query
#include "apt_home_test.h"
// REPLY_REJECT to a SLEEP_QUERY (s_apt_sleep_reject.input: "2 SLEEP"). Rejecting a query is
// not accepted; what the system does after a rejection is on no page.
void test_main(void) {
  ah_setup(1);
  vb_wait(vb_done);                                   // pair 1
  vb_wait(vb_done);                                   // pair 2: the notification is queued
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x000B0040u; cmd[1] = 0x300;               // InquireNotification: 3
  CHECK(ah_send() == 0 && cmd[2] == 3);
  cmd[0] = 0x003E0080u; cmd[1] = 0x300; cmd[2] = 0;   // ReplySleepQuery REPLY_REJECT
  ah_send();
  PASS("s_apt_sleep_reject");   // reaching this line is the failure
}
