// expect-stop: APT:A SetApplicationCpuTimeLimit percentage 31
#include "apt_test.h"

// SetApplicationCpuTimeLimit stops above 30, the largest percentage this title's
// ExHeader is known to allow (docs/titles/msr.md, section 4).
void test_main(void) {
  const uint32_t apt = apt_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x004F0080u;
  cmd[1] = 1;
  cmd[2] = 31;
  struct Regs r = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  PASS("s_apt_cpu_time_percent_high");   // reaching this line is the failure
}
