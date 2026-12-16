#include "guest_test.h"

void test_main(void) {
  // The application memory size the loader publishes: 64 MiB at configuration memory +0x40
  // (3dbrew "Configuration Memory", https://www.3dbrew.org/wiki/Configuration_Memory).
  CHECK(*(volatile uint32_t*)0x1FF80040u == 0x04000000u);

  struct Regs a = {{0, 0xFFFF8001u, 0, 0, 0, 0}};
  svc_call(0x38, &a);                              // GetResourceLimit(current process)
  CHECK(a.r[0] == 0);
  const uint32_t limit = a.r[1];
  CHECK(limit != 0 && limit != 0xFFFF8001u);

  uint32_t name = 1;                               // committed memory
  uint32_t value[2] = {0xAAAAAAAAu, 0xBBBBBBBBu};  // one 64-bit output, low word first
  struct Regs b = {{(uint32_t)value, limit, (uint32_t)&name, 1, 0, 0}};
  svc_call(0x3A, &b);
  CHECK(b.r[0] == 0);
  CHECK(value[1] == 0);                            // far below 4 GiB
  CHECK(value[0] >= 0x4000u);                      // at least the 16 KiB stack
  CHECK(value[0] < 0x04000000u);                   // and less than all of the memory
  CHECK((value[0] & 0xFFFu) == 0);                 // whole pages

  struct Regs c = {{(uint32_t)value, 0x12345678u, (uint32_t)&name, 1, 0, 0}};
  svc_call(0x3A, &c);                              // not a handle
  CHECK(c.r[0] & 0x80000000u);

  struct Regs d = {{0x00000010u, limit, (uint32_t)&name, 1, 0, 0}};
  value[0] = 0xAAAAAAAAu;
  svc_call(0x3A, &d);                              // output pointer outside guest memory
  CHECK(d.r[0] & 0x80000000u);
  CHECK(value[0] == 0xAAAAAAAAu);                  // and nothing was written

  struct Regs e = {{limit, 0, 0, 0, 0, 0}};
  svc_call(0x23, &e);                              // CloseHandle
  CHECK(e.r[0] == 0);
  PASS("reslimit");
}
