#include "guest_test.h"
// A guest thread starts with lr = 0x01000000, the first stub of the stub area (entry.s
// RETURN_TRAP, patch.cpp kReturnTrap), not an address in the guest's own text: the word must be
// the same in every guest build. The stub itself jumps to the trap: s_thread_return.c and
// s_thread_return_thumb.c return through it and must still stop by name.
static uint64_t stack[256];
static volatile uint32_t seen_lr, runs;

static void __attribute__((noinline)) entry(uint32_t arg) {   // priority 0x2F: runs at once
  (void)arg;
  seen_lr = (uint32_t)__builtin_return_address(0);
  runs = runs + 1;
  struct Regs e = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x09, &e);                                 // ExitThread: does not return
}

void test_main(void) {
  struct Regs c = {{0x2F, (uint32_t)entry, 0, (uint32_t)(stack + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);                                 // CreateThread, processor -2
  CHECK(c.r[0] == 0);
  CHECK(runs == 1);
  CHECK(seen_lr == 0x01000000u);
  PASS("thread_lr");
}
