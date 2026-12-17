// expect-stop: APT:A SetApplicationCpuTimeLimit index 0x00000000
#include "apt_test.h"

// SetApplicationCpuTimeLimit requires request word 1 to be 1.
void test_main(void) {
  const uint32_t apt = apt_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x004F0080u;
  cmd[1] = 0;
  cmd[2] = 30;
  struct Regs r = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  PASS("s_apt_cpu_time_index");   // reaching this line is the failure
}
