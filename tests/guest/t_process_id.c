#include "guest_test.h"

// svc 0x35 GetProcessId for the current process (0xFFFF8001): result 0 and the same ID every
// time (runtime/hle/svc_reslimit.cpp; its value is an ASSUMPTION).
void test_main(void) {
  struct Regs a = {{0, 0xFFFF8001u, 0, 0, 0, 0}};
  svc_call(0x35, &a);
  CHECK(a.r[0] == 0);
  CHECK(a.r[1] == 0x28u);
  struct Regs b = {{0, 0xFFFF8001u, 0, 0, 0, 0}};
  svc_call(0x35, &b);
  CHECK(b.r[0] == 0 && b.r[1] == a.r[1]);
  PASS("process_id");
}
