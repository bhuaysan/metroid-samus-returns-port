#include "guest_test.h"

void test_main(void) {
  struct Regs a = {{0x11111111u, 0, 0, 0, 0, 0}};
  svc_call(0x21, &a);                       // CreateAddressArbiter
  CHECK(a.r[0] == 0);
  const uint32_t first = a.r[1];
  CHECK(first != 0);
  CHECK(first != 0xFFFF8000u && first != 0xFFFF8001u);

  struct Regs b = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x21, &b);
  CHECK(b.r[0] == 0);
  CHECK(b.r[1] != 0 && b.r[1] != first);    // two objects, two handles

  struct Regs c = {{first, 0, 0, 0, 0, 0}};
  svc_call(0x23, &c);                       // CloseHandle
  CHECK(c.r[0] == 0);

  struct Regs d = {{first, 0, 0, 0, 0, 0}};
  svc_call(0x23, &d);                       // closing it twice must fail
  CHECK(d.r[0] & 0x80000000u);

  struct Regs e = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x23, &e);                       // handle 0 was never open
  CHECK(e.r[0] & 0x80000000u);

  struct Regs f = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x21, &f);                       // a closed value is never handed out again
  CHECK(f.r[0] == 0 && f.r[1] != first);
  PASS("handles");
}
