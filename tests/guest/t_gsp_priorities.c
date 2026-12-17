#include "gsp_test.h"

// gsp::Gpu SetInternalPriorities with 0x19 for GSP's thread of this session and 0x1A for its
// command queue reader. GSP has no threads of its own here, so the values change nothing: the
// answer is result 0, and the session still works.
static uint32_t priorities(uint32_t gsp, uint32_t session, uint32_t queue) {
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x001E0080u; cmd[1] = session; cmd[2] = queue;
  struct Regs r = {{gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  return r.r[0];
}

void test_main(void) {
  const uint32_t gsp = gsp_session();
  CHECK(priorities(gsp, 0x19, 0x1A) == 0);
  CHECK(t_cmd()[0] == 0x001E0040u && t_cmd()[1] == 0);   // header, result
  gsp_acquire(gsp, 0, 0, 0xFFFF8001u);                // rights are taken afterward
  CHECK(t_cmd()[0] == 0x00160040u && t_cmd()[1] == 0);
  CHECK(priorities(gsp, 0x19, 0x1A) == 0);
  CHECK(t_cmd()[0] == 0x001E0040u && t_cmd()[1] == 0);
  PASS("gsp_priorities");
}
