// expect-stop: guest thread returned from its entry 0x00110360
#include "guest_test.h"
// A created thread that returns from its entry function instead of calling ExitThread. 3dbrew
// "Multi-threading" (https://www.3dbrew.org/wiki/Multi-threading), CreateThread, gives a new
// thread only sp and r0, so what such a return reaches on a 3DS is unknown: it must stop by
// name, never run the function again.
// 0x00110360 is where tests/guest/build.sh places `returns` below. If this file, rt.s or
// rt_mem.c changes, the run fails loudly with the new address; read it with
//   llvm-nm <fixtures>/s_thread_return.elf | grep ' returns$'
// and put it into the first line.
static uint64_t stack[256];
static volatile uint32_t runs;

static void returns(uint32_t arg) {   // priority 0x2F: runs before CreateThread returns
  (void)arg;
  runs = runs + 1;
  t_print("thread returns");
}

void test_main(void) {
  struct Regs c = {{0x2F, (uint32_t)returns, 0, (uint32_t)(stack + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);                 // CreateThread, processor -2
  CHECK(c.r[0] == 0);
  CHECK(runs == 1);
  PASS("s_thread_return");            // reaching this line is the failure
}
