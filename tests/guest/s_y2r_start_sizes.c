// expect-stop: y2r:u StartConversion: sizes Y 0x100 U 0x20 V 0x40 out 0x300 for 16x16
#include "y2r_test.h"
// StartConversion converts exactly one picture per transfer (runtime/hle/ipc_y2r.cpp convert):
// a 16x16 YUV420 picture has 0x40 bytes of U. A U transfer of 0x20 bytes, in guest memory and
// accepted by SetSendingU, is half a plane: the conversion would read U past what it gathered.
static uint8_t y[16 * 16], u[8 * 8], v[8 * 8], out[16 * 16 * 3];
void test_main(void) {
  const uint32_t y2r = y2r_session();
  y2r_settings(y2r, 16, 16);
  CHECK(y2r_transfer(y2r, 0x00100102u, (uint32_t)y, sizeof y, 16, 0) == 0 && t_cmd()[1] == 0);
  CHECK(y2r_transfer(y2r, 0x00110102u, (uint32_t)u, 0x20, 8, 0) == 0 && t_cmd()[1] == 0);
  CHECK(y2r_transfer(y2r, 0x00120102u, (uint32_t)v, sizeof v, 8, 0) == 0 && t_cmd()[1] == 0);
  CHECK(y2r_transfer(y2r, 0x00180102u, (uint32_t)out, sizeof out, 16 * 3 * 8, 0) == 0 &&
        t_cmd()[1] == 0);
  y2r_word(y2r, 0x00260000u, 0);                      // StartConversion
  PASS("s_y2r_start_sizes");   // reaching this line is the failure
}
