#include "gsp_test.h"

// gsp::Gpu StoreDataCache of a buffer in this title's linear heap: result 0, and the memory is
// left as it was - no data cache is modelled and our GPU reads nothing from guest memory yet.
static uint32_t store(uint32_t gsp, uint32_t addr, uint32_t size) {
  uint32_t* cmd = t_cmd();
  cmd[0] = 0x001F0082u; cmd[1] = addr; cmd[2] = size; cmd[3] = 0; cmd[4] = 0xFFFF8001u;
  struct Regs r = {{gsp, 0, 0, 0, 0, 0}};
  svc_call(0x32, &r);
  return r.r[0];
}

void test_main(void) {
  struct Regs l = {{0x10003, 0, 0, 0x3000, 3, 0}};    // ControlMemory: commit linear memory
  svc_call(0x01, &l);
  CHECK(l.r[0] == 0 && l.r[1] == 0x30000000u);
  volatile uint32_t* word = (volatile uint32_t*)0x30000600u;
  *word = 0x5A5AA5A5u;
  const uint32_t gsp = gsp_session();
  CHECK(store(gsp, 0x30000600u, 0x2000) == 0);        // a buffer inside the commit
  CHECK(t_cmd()[0] == 0x001F0040u && t_cmd()[1] == 0);   // header, result
  CHECK(store(gsp, 0x30002FF0u, 0x10) == 0);          // ending at the last byte of the commit
  CHECK(t_cmd()[0] == 0x001F0040u && t_cmd()[1] == 0);
  CHECK(*word == 0x5A5AA5A5u);
  PASS("gsp_store_data");
}
