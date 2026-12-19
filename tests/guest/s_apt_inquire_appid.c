// expect-stop: InquireNotification AppID 0x00000301
#include "apt_home_test.h"
// InquireNotification for another AppID than the game's 0x300, a HOME queued
// (s_apt_inquire_appid.input: "2 HOME").
void test_main(void) {
  ah_setup(1);
  vb_wait(vb_done);                                   // pair 1
  vb_wait(vb_done);                                   // pair 2: the notification is queued
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x000B0040u; cmd[1] = 0x301;
  ah_send();
  PASS("s_apt_inquire_appid");   // reaching this line is the failure
}
