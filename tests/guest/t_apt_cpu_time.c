#include "apt_test.h"

// SetApplicationCpuTimeLimit stores the percentage GetApplicationCpuTimeLimit returns.
void test_main(void) {
  const uint32_t apt = apt_session();
  uint32_t* cmd = t_cmd();

  cmd[0] = 0x004F0080u;                               // SetApplicationCpuTimeLimit
  cmd[1] = 1;
  cmd[2] = 30;
  struct Regs s = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &s);
  CHECK(s.r[0] == 0);
  CHECK(cmd[0] == 0x004F0040u);                       // 1 normal word, no translate words
  CHECK(cmd[1] == 0);                                 // result

  cmd[0] = 0x00500040u;                               // GetApplicationCpuTimeLimit
  cmd[1] = 1;
  cmd[2] = 0xDEADBEEFu;
  struct Regs g = {{apt, 0, 0, 0, 0, 0}};
  svc_call(0x32, &g);
  CHECK(g.r[0] == 0);
  CHECK(cmd[0] == 0x00500080u);                       // 2 normal words, no translate words
  CHECK(cmd[1] == 0);                                 // result
  CHECK(cmd[2] == 30);                                // the stored percentage
  PASS("apt_cpu_time");
}
