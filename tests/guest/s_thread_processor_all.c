// expect-stop: CreateThread on processor -1
#include "guest_test.h"
// Processor id -1, "all CPUs" (3dbrew "Multi-threading"), is not implemented and stops.
static uint64_t stack[16];
static void worker(uint32_t arg) {
  (void)arg;
  struct Regs x = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x09, &x);                 // ExitThread
}
void test_main(void) {
  struct Regs c = {{0x2F, (uint32_t)worker, 0, (uint32_t)(stack + 16), 0xFFFFFFFFu, 0}};
  svc_call(0x08, &c);
  PASS("s_thread_processor_all");   // reaching this line is the failure
}
