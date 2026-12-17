// expect-stop: guest thread returned from its entry 0x
#include "guest_test.h"
// The same as s_thread_return, but the thread entry is Thumb code (bit 0 of the entry address
// set, as for a Thumb function pointer). It must stop by name as well.
static uint64_t stack[256];
__attribute__((target("thumb"), noinline)) static void returns(uint32_t arg) { (void)arg; }
void test_main(void) {
  CHECK(((uint32_t)returns & 1) == 1);
  struct Regs c = {{0x2F, (uint32_t)returns, 0, (uint32_t)(stack + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);
  PASS("s_thread_return_thumb"); // reaching this line is the failure
}
