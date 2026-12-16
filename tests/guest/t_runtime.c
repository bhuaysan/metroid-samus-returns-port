// The test framework tested on itself: a service call goes out and comes back with every
// register the call does not write still holding what the test put there.
#include "guest_test.h"

void test_main(void) {
  static const char text[] = "runtime: hello";
  struct Regs a = {{(uint32_t)text, sizeof text - 1, 0x22222222u, 0x33333333u, 0x44444444u, 0x55555555u}};
  svc_call(0x3D, &a);  // OutputDebugString writes no register
  CHECK(a.r[0] == (uint32_t)text);
  CHECK(a.r[1] == sizeof text - 1);
  CHECK(a.r[2] == 0x22222222u);
  CHECK(a.r[3] == 0x33333333u);
  CHECK(a.r[4] == 0x44444444u);
  CHECK(a.r[5] == 0x55555555u);
  PASS("runtime");
}
