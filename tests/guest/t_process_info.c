#include "guest_test.h"

// svc 0x2B GetProcessInfo for the current process and type 20: the LINEAR virtual-memory
// offset is 0x20000000 - 0x30000000 = 0xF0000000 in the low word (3dbrew "SVC", section
// GetProcessInfo; this title's LINEAR base in docs/titles/msr.md, sections 4 and 8). The high
// word is 0 (ASSUMPTION: the 32-bit offset is zero-extended; see svc_reslimit.cpp), every time.
void test_main(void) {
  struct Regs a = {{0, 0xFFFF8001u, 0x14u, 0, 0, 0}};
  svc_call(0x2B, &a);
  CHECK(a.r[0] == 0);
  CHECK(a.r[1] == 0xF0000000u);
  CHECK(a.r[2] == 0);
  struct Regs b = {{0, 0xFFFF8001u, 0x14u, 0, 0, 0}};
  svc_call(0x2B, &b);
  CHECK(b.r[0] == 0 && b.r[1] == a.r[1] && b.r[2] == a.r[2]);
  PASS("process_info");
}
