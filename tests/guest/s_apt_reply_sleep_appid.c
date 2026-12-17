// expect-stop: APT:A ReplySleepQuery AppID 0x00000301 reply 0
#include "apt_test.h"
// ReplySleepQuery with another AppID, QueryReply valid.
void test_main(void) {
  const uint32_t apt = apt_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x003E0080u;
  cmd[1] = 0x301;                                    // AppID 0x301 (not 0x300)
  cmd[2] = 0;                                        // REPLY_REJECT
  struct Regs q = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);
  PASS("s_apt_reply_sleep_appid");   // reaching this line is the failure
}
