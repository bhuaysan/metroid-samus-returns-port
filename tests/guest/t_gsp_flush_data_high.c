#include "gsp_test.h"

// FlushDataCache of a buffer high in this title's linear region (the last page of a 4 MiB
// commit, far above its first pages) is answered like one at the start: the linear region is
// 0x30000000-0x38000000 (docs/titles/msr.md sections 4 and 8).
static uint32_t flush(uint32_t gsp, uint32_t addr, uint32_t size) {
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x00080082u; cmd[1] = addr; cmd[2] = size; cmd[3] = 0; cmd[4] = 0xFFFF8001u;
  struct Regs r = {{gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  return r.r[0];
}
void test_main(void) {
  struct Regs l = {{0x10003, 0, 0, 0x400000, 3, 0}};  // ControlMemory: commit 4 MiB, linear
  svc_call(0x01, &l);
  CHECK(l.r[0] == 0 && l.r[1] == 0x30000000u);
  const uint32_t gsp = gsp_session();
  CHECK(flush(gsp, 0x303FF000u, 0x1000) == 0);        // the last page, to its last byte
  CHECK(t_cmd()[0] == 0x00080040u && t_cmd()[1] == 0);
  CHECK(flush(gsp, 0x303FFFFFu, 1) == 0);             // the very last byte
  CHECK(t_cmd()[0] == 0x00080040u && t_cmd()[1] == 0);
  CHECK(flush(gsp, 0x30100000u, 0x2000) == 0);        // and one in the middle
  PASS("gsp_flush_data_high");
}
