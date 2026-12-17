// expect-stop: ControlArchive action 1 input 0x1 output 0x1
#include "save_test.h"
void test_main(void) {   // ControlArchive action 1 (a timestamp): the game sends action 0 only
  static uint8_t in, out;
  const uint32_t fs = sv_session();
  const uint32_t archive = sv_save_archive(fs);
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x080D0144u; cmd[1] = archive; cmd[2] = 0; cmd[3] = 1; cmd[4] = 1; cmd[5] = 1;
  cmd[6] = 0x1A; cmd[7] = (uint32_t)&in; cmd[8] = 0x1C; cmd[9] = (uint32_t)&out;
  sv_send(fs);
  PASS("s_fs_save_control_action");   // reaching this line is the failure
}
