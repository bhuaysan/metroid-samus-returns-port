// expect-stop: GetResourceLimitCurrentValues name 9
#include "guest_test.h"

void test_main(void) {
  struct Regs a = {{0, 0xFFFF8001u, 0, 0, 0, 0}};
  svc_call(0x38, &a);
  uint32_t name = 9;
  uint32_t value[2] = {0, 0};
  struct Regs b = {{(uint32_t)value, a.r[1], (uint32_t)&name, 1, 0, 0}};
  svc_call(0x3A, &b);
  PASS("s_reslimit_name");   // reaching this line is the failure
}
