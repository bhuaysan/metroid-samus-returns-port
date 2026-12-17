// expect-stop: FSFile Read into 0x1ff80000, 0x8 bytes: read-only memory
#include "fs_test.h"
static const uint32_t path[3] = {0, 0, 0};
void test_main(void) {
  const uint32_t fs = fs_session();
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x08030204u; cmd[1] = 0; cmd[2] = 3; cmd[3] = 1; cmd[4] = 1; cmd[5] = 2; cmd[6] = 12;
  cmd[7] = 1; cmd[8] = 0; cmd[9] = 0x4802; cmd[10] = (uint32_t)path; cmd[11] = 0x30002;
  cmd[12] = (uint32_t)path;
  fs_send(fs);
  const uint32_t file = cmd[3];
  cmd[0] = 0x080200C2u; cmd[1] = 0; cmd[2] = 0; cmd[3] = 8; cmd[4] = 0x8C;
  cmd[5] = 0x1FF80000u;   // the read-only configuration page: guest_range_ok accepts it,
                          // guest_range_writable does not
  fs_send(file);
  PASS("s_fs_read_dest_config");  // reaching this line is the failure
}
