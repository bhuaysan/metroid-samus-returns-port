#include "guest_test.h"

static uint32_t dup(uint32_t original, uint32_t* out) {
  struct Regs r = {{0, original, 0, 0, 0, 0}};
  svc_call(0x27, &r);
  *out = r.r[1];
  return r.r[0];
}
static uint32_t close_handle(uint32_t handle) {
  struct Regs r = {{handle, 0, 0, 0, 0, 0}};
  svc_call(0x23, &r);
  return r.r[0];
}

void test_main(void) {
  uint32_t t1, t2, t3;
  CHECK(dup(0xFFFF8000u, &t1) == 0);          // the current thread
  CHECK(t1 != 0 && t1 != 0xFFFF8000u);
  CHECK(dup(0xFFFF8000u, &t2) == 0);
  CHECK(t2 != t1);                            // a new handle each time
  CHECK(dup(t1, &t3) == 0);                   // a real handle can be duplicated too
  CHECK(t3 != t1 && t3 != t2);
  CHECK(close_handle(t1) == 0);
  CHECK(close_handle(t2) == 0);
  CHECK(close_handle(t3) == 0);
  CHECK(dup(t1, &t3) & 0x80000000u);          // a closed handle cannot be duplicated
  CHECK(dup(0, &t3) & 0x80000000u);           // and 0 is never a handle
  CHECK(dup(0xFFFF8000u, &t1) == 0);          // and the thread itself is still there
  CHECK(close_handle(t1) == 0);

  struct Regs a = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x21, &a);                         // an arbiter, to duplicate another kind
  CHECK(a.r[0] == 0);
  uint32_t copy;
  CHECK(dup(a.r[1], &copy) == 0);
  CHECK(close_handle(a.r[1]) == 0);           // closing the original...
  CHECK(close_handle(copy) == 0);             // ...leaves the copy open until it is closed
  CHECK(close_handle(copy) & 0x80000000u);
  PASS("duplicate");
}
