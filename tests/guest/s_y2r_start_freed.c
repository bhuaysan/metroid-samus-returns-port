// expect-stop: y2r:u StartConversion: the receiving buffer at
#include "y2r_test.h"
// SetReceiving accepts a buffer in guest memory; the guest then frees its page (ControlMemory
// free) before StartConversion. The conversion must stop by name instead of writing the page
// (a host fault, exit 139, without the re-check in ipc_y2r.cpp convert).
static uint8_t y[16 * 16], u[8 * 8], v[8 * 8];
void test_main(void) {
  struct Regs a = {{0x10003, 0, 0, 0x1000, 3, 0}};     // ControlMemory commit, one heap page
  svc_call(0x01, &a);
  CHECK(a.r[0] == 0);
  uint8_t* out = (uint8_t*)a.r[1];
  const uint32_t y2r = y2r_session();
  y2r_settings(y2r, 16, 16);
  CHECK(y2r_transfer(y2r, 0x00100102u, (uint32_t)y, sizeof y, 16, 0) == 0 && t_cmd()[1] == 0);
  CHECK(y2r_transfer(y2r, 0x00110102u, (uint32_t)u, sizeof u, 8, 0) == 0 && t_cmd()[1] == 0);
  CHECK(y2r_transfer(y2r, 0x00120102u, (uint32_t)v, sizeof v, 8, 0) == 0 && t_cmd()[1] == 0);
  CHECK(y2r_transfer(y2r, 0x00180102u, (uint32_t)out, 16 * 16 * 3, 16 * 3 * 8, 0) == 0 &&
        t_cmd()[1] == 0);
  struct Regs f = {{0x10001, (uint32_t)out, 0, 0x1000, 0, 0}};   // ControlMemory free
  svc_call(0x01, &f);
  CHECK(f.r[0] == 0);
  y2r_word(y2r, 0x00260000u, 0);                       // StartConversion
  PASS("s_y2r_start_freed");   // reaching this line is the failure
}
