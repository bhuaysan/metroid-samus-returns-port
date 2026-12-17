#include "guest_test.h"

// A thread's handle, object and host resources go away once it has exited and its last handle
// is closed. 2000 create/exit/close cycles: more than the 1024-entry handle table holds, so a
// thread that leaked even one handle would stop the program with "handle table full" long
// before the end.
static uint64_t stack[256];
static volatile uint32_t runs;

static void child(uint32_t arg) {                     // priority 0x2F: runs before CreateThread returns
  runs = runs + arg;
  struct Regs x = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x09, &x);                                 // ExitThread
  for (;;) {
  }
}

void test_main(void) {
  for (uint32_t i = 0; i < 2000; ++i) {
    struct Regs c = {{0x2F, (uint32_t)child, 1, (uint32_t)(stack + 256), 0xFFFFFFFEu, 0}};
    svc_call(0x08, &c);                               // CreateThread
    CHECK(c.r[0] == 0);
    CHECK(runs == i + 1);
    uint32_t h = c.r[1];
    struct Regs w = {{0xFFFFFFFFu, (uint32_t)&h, 1, 0, 0xFFFFFFFFu, 0}};
    svc_call(0x25, &w);                               // it has exited: signalled, no block
    CHECK(w.r[0] == 0 && w.r[1] == 0);
    struct Regs k = {{h, 0, 0, 0, 0, 0}};
    svc_call(0x23, &k);                               // CloseHandle: its last handle
    CHECK(k.r[0] == 0);
  }
  PASS("thread_cycles");
}
