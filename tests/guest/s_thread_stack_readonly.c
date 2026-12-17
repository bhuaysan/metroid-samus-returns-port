// expect-stop: CreateThread stack top 0x08001000: read-only memory
#include "guest_test.h"
// guest_enter stores the entry at stack_top - 4. A test program's own code is writable (one RWE
// segment), so the read-only stack is a heap page committed with permission 1 (read):
// ControlMemory registers it read-only, and CreateThread must stop by name instead of letting
// the store fault inside guest_enter.
static void entry(uint32_t arg) { (void)arg; }
void test_main(void) {
  struct Regs m = {{3, 0x08000000u, 0, 0x1000, 1, 0}};
  svc_call(0x01, &m);                                  // ControlMemory COMMIT, read-only
  CHECK(m.r[0] == 0 && m.r[1] == 0x08000000u);
  struct Regs c = {{0x2F, (uint32_t)entry, 0, 0x08001000u, 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);                                  // CreateThread, stack top at its end
  PASS("s_thread_stack_readonly");   // reaching this line is the failure
}
