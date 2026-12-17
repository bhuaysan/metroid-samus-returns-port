// expect-stop: APT:A GetApplicationCpuTimeLimit index 0x00000000
#include "apt_test.h"

// GetApplicationCpuTimeLimit requires request word 1 to be 1.
void test_main(void) {
  const uint32_t apt = apt_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00500040u;
  cmd[1] = 0;
  struct Regs r = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  PASS("s_apt_get_cpu_time_index");   // reaching this line is the failure
}
