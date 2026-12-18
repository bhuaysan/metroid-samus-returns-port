// expect-stop: InquireNotification with no notification queued
#include "apt_home_test.h"
// InquireNotification with nothing queued: the page gives NOTIFICATION_NONE (0) (NS and APT
// Services, Notification), but what NS does with the request beyond that is on no saved page.
void test_main(void) {
  ah_setup(1);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x000B0040u; cmd[1] = 0x300;
  ah_send();
  PASS("s_apt_inquire_none");   // reaching this line is the failure
}
