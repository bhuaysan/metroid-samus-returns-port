#include "guest_test.h"

static uint32_t committed(uint32_t limit, uint32_t* out) {  // GetResourceLimitCurrentValues(name 1)
  uint32_t name = 1;
  struct Regs r = {{(uint32_t)out, limit, (uint32_t)&name, 1, 0, 0}};
  svc_call(0x3A, &r);
  return r.r[0];
}

void test_main(void) {
  struct Regs lim = {{0, 0xFFFF8001u, 0, 0, 0, 0}};
  svc_call(0x38, &lim);
  CHECK(lim.r[0] == 0);
  uint32_t before[2], after[2];
  CHECK(committed(lim.r[1], before) == 0);

  struct Regs a = {{3, 0x08000000u, 0, 0x2000, 3, 0}};          // commit two heap pages
  svc_call(0x01, &a);
  CHECK(a.r[0] == 0);
  CHECK(a.r[1] == 0x08000000u);
  volatile uint32_t* heap = (volatile uint32_t*)0x08000000u;
  CHECK(heap[0] == 0 && heap[0x7FF] == 0);                       // fresh memory is zero
  heap[0] = 0x00C0FFEEu;
  heap[0x7FF] = 0x12345678u;                                     // the last word of the two pages
  CHECK(heap[0] == 0x00C0FFEEu && heap[0x7FF] == 0x12345678u);
  CHECK(committed(lim.r[1], after) == 0);
  CHECK(after[0] == before[0] + 0x2000u);                        // the kernel counts it

  // A handler must now accept a pointer into the new memory as an output buffer.
  CHECK(committed(lim.r[1], (uint32_t*)0x08001000u) == 0);
  CHECK(*(volatile uint32_t*)0x08001000u == after[0]);

  struct Regs l1 = {{0x10003, 0, 0, 0x3000, 3, 0}};              // linear: the kernel picks
  svc_call(0x01, &l1);
  CHECK(l1.r[0] == 0);
  CHECK(l1.r[1] == 0x14000000u);
  struct Regs l2 = {{0x10003, 0, 0, 0x1000, 3, 0}};
  svc_call(0x01, &l2);
  CHECK(l2.r[0] == 0);
  CHECK(l2.r[1] == 0x14003000u);                                 // directly after the first
  *(volatile uint32_t*)0x14003FFCu = 0xABCDEF01u;
  CHECK(*(volatile uint32_t*)0x14003FFCu == 0xABCDEF01u);

  struct Regs f = {{1, 0x08000000u, 0, 0x2000, 0, 0}};           // free the heap pages
  svc_call(0x01, &f);
  CHECK(f.r[0] == 0);
  uint32_t end[2];
  CHECK(committed(lim.r[1], end) == 0);
  CHECK(end[0] == before[0] + 0x4000u);                          // only the linear pages remain
  // The freed range is no longer guest memory: a handler must refuse a pointer into it.
  CHECK(committed(lim.r[1], (uint32_t*)0x08000000u) & 0x80000000u);
  PASS("memory");
}
