#include "guest_test.h"

// svc 0x37 GetThreadId. 3dbrew "SVC" lists GetThreadId(u32* threadId, Handle thread), but the
// saved Kernel ABI page has no 0x37 register row. The one game site saves r0 itself, passes the
// thread handle in r1, issues svc 0x37, and stores the returned r1 into the saved r0
// (docs/titles/msr.md, section 10). So r0 is the result, r1 is the handle in and the ID out, and
// r0 is not a pointer the call writes through. The ID's value is an ASSUMPTION in
// runtime/hle/svc_reslimit.cpp: stable, unique and non-zero is all the game needs.
#define INVALID_HANDLE 0xD8E007F7u
static uint64_t stack_second[256];
static volatile uint32_t second_self_id;

static void second(uint32_t arg) {
  (void)arg;
  struct Regs id = {{0, 0xFFFF8000u, 0, 0, 0, 0}};
  svc_call(0x37, &id);                                // its own current-thread alias
  second_self_id = id.r[1];
  struct Regs x = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x09, &x);                                 // ExitThread
  for (;;) {
  }
}

void test_main(void) {
  // r0 = 0 is not the handle: the handle is r1, and the result stays in r0 while the ID comes
  // back in r1.
  struct Regs a = {{0, 0xFFFF8000u, 0, 0, 0, 0}};
  svc_call(0x37, &a);
  CHECK(a.r[0] == 0);
  CHECK(a.r[1] != 0);
  uint32_t main_id = a.r[1];
  struct Regs b = {{0, 0xFFFF8000u, 0, 0, 0, 0}};
  svc_call(0x37, &b);
  CHECK(b.r[0] == 0 && b.r[1] == main_id);

  // A duplicated handle of the same thread names the same object and gives the same ID.
  struct Regs d = {{0, 0xFFFF8000u, 0, 0, 0, 0}};
  svc_call(0x27, &d);                                 // DuplicateHandle
  CHECK(d.r[0] == 0 && d.r[1] != 0 && d.r[1] != 0xFFFF8000u);
  struct Regs e = {{0, d.r[1], 0, 0, 0, 0}};
  svc_call(0x37, &e);
  CHECK(e.r[0] == 0 && e.r[1] == main_id);
  struct Regs close = {{d.r[1], 0, 0, 0, 0, 0}};
  svc_call(0x23, &close);                             // CloseHandle
  CHECK(close.r[0] == 0);

  // A second thread gets a different non-zero ID, through its handle and its own alias.
  struct Regs c = {{0x2F, (uint32_t)second, 0, (uint32_t)(stack_second + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);                                 // CreateThread; runs at once and exits
  CHECK(c.r[0] == 0 && c.r[1] != 0);
  CHECK(second_self_id != 0 && second_self_id != main_id);
  struct Regs f = {{0, c.r[1], 0, 0, 0, 0}};
  svc_call(0x37, &f);
  CHECK(f.r[0] == 0 && f.r[1] == second_self_id && f.r[1] != main_id);

  // Invalid and wrong-kind handles return 0xD8E007F7.
  struct Regs bad = {{0, 0x12345678u, 0, 0, 0, 0}};
  svc_call(0x37, &bad);
  CHECK(bad.r[0] == INVALID_HANDLE);
  struct Regs ev = {{0, 1, 0, 0, 0, 0}};
  svc_call(0x17, &ev);                                // CreateEvent
  CHECK(ev.r[0] == 0);
  struct Regs wrong = {{0, ev.r[1], 0, 0, 0, 0}};
  svc_call(0x37, &wrong);
  CHECK(wrong.r[0] == INVALID_HANDLE);
  PASS("thread_id");
}
