// expect-stop: y2r:u SetSendingY at 0x08000000, 0x1080 bytes: not guest memory
#include "y2r_test.h"
// A transfer's guest bytes (runtime/hle/ipc_y2r.cpp transfer_span): 0x880 bytes in units of
// 0x100 with 0x100 skipped after each are 8 whole units, 8 gaps and a last unit of 0x80 bytes:
// 8 x 0x200 + 0x80 = 0x1080 bytes from the start. The buffer is the one committed heap page
// 0x08000000+0x1000, so the last 0x80 bytes lie past its end and the request must stop.
void test_main(void) {
  struct Regs m = {{3, 0x08000000u, 0, 0x1000, 3, 0}};
  svc_call(0x01, &m);                                 // ControlMemory COMMIT, read-write
  CHECK(m.r[0] == 0 && m.r[1] == 0x08000000u);
  const uint32_t y2r = y2r_session();
  y2r_transfer(y2r, 0x00100102u, 0x08000000u, 0x880, 0x100, 0x100);   // SetSendingY
  PASS("s_y2r_sending_end");   // reaching this line is the failure
}
