// expect-stop: ReplySleepNotificationComplete with no sleep accepted
#include "apt_test.h"
void test_main(void) {   // only after NOTIFICATION_SLEEP_ACCEPTED
  const uint32_t apt = apt_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00020080u; cmd[1] = 0x300; cmd[2] = 0;   // Initialize
  struct Regs q = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);
  cmd[0] = 0x003F0040u; cmd[1] = 0x300;
  struct Regs r = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  PASS("s_apt_sleep_complete_early");   // reaching this line is the failure
}
