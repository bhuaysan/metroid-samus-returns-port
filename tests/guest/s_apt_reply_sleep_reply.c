// expect-stop: APT:A ReplySleepQuery AppID 0x00000300 reply 3
#include "apt_test.h"
// ReplySleepQuery with QueryReply 3, outside 0..2.
void test_main(void) {
  const uint32_t apt = apt_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x003E0080u;
  cmd[1] = 0x300;                                    // AppID
  cmd[2] = 3;                                        // not a QueryReply
  struct Regs q = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &q);
  PASS("s_apt_reply_sleep_reply");   // reaching this line is the failure
}
