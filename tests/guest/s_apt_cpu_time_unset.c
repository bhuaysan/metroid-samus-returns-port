// expect-stop: APT:A GetApplicationCpuTimeLimit before SetApplicationCpuTimeLimit
#include "apt_test.h"

// GetApplicationCpuTimeLimit stops by name before any SetApplicationCpuTimeLimit.
void test_main(void) {
  const uint32_t apt = apt_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00500040u;
  cmd[1] = 1;
  struct Regs r = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  PASS("s_apt_cpu_time_unset");   // reaching this line is the failure
}
