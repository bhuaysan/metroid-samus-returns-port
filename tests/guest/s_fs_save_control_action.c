// expect-stop: ControlArchive action 0x00000001
#include "save_test.h"
static uint8_t in, out;
void test_main(void) {
  const uint32_t fs = save_start();
  const uint64_t archive = save_open_archive(fs);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x080D0144u; cmd[1] = (uint32_t)archive; cmd[2] = (uint32_t)(archive >> 32);
  cmd[3] = 1; cmd[4] = 1; cmd[5] = 1; cmd[6] = 0x1A; cmd[7] = (uint32_t)&in;
  cmd[8] = 0x1C; cmd[9] = (uint32_t)&out;  // action 1 is not commit
  fs_send(fs);
  PASS("s_fs_save_control_action");  // reaching this line is the failure
}
