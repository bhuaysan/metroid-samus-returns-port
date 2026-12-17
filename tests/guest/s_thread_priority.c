// expect-stop: CreateThread priority 0x17
#include "guest_test.h"
// Priorities below 0x18 are outside the userland range (3dbrew "Multi-threading",
// https://www.3dbrew.org/wiki/Multi-threading); no saved page gives the result for them, so
// this runtime stops by name.
static uint64_t stack[16];
void test_main(void) {
  struct Regs c = {{0x17, (uint32_t)test_main, 0, (uint32_t)(stack + 16), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);
  PASS("s_thread_priority");    // reaching this line is the failure
}
