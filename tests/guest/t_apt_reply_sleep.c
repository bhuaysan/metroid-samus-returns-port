// ReplySleepQuery on a fresh APT:A session: QueryReply 0, 1 and 2 are all accepted and answered
// with header 0x003E0040 and result 0, and nothing beyond word 1 is written.
#include "apt_test.h"

void test_main(void) {
  const uint32_t apt = apt_session();
  uint32_t* cmd = t_cmd();
  for (uint32_t reply = 0; reply <= 2; ++reply) {
    cmd[0] = 0x003E0080u;
    cmd[1] = 0x300;                                    // AppID
    cmd[2] = reply;                                    // QueryReply
    for (uint32_t i = 3; i < 0x40; ++i) cmd[i] = 0xA5A5A500u + i;
    struct Regs q = {{apt, 0, 0, 0, 0, 0}};
    svc_call(0x32, &q);
    CHECK(q.r[0] == 0);
    CHECK(cmd[0] == 0x003E0040u && cmd[1] == 0);
    CHECK(cmd[2] == reply);
    for (uint32_t i = 3; i < 0x40; ++i) CHECK(cmd[i] == 0xA5A5A500u + i);
  }
  PASS("apt_reply_sleep");
}
