// expect-stop: , thread slot 1 (SIGSEGV)
// expect-pc-in: reads_null
#include "guest_test.h"

// A data abort in a created guest thread (slot 1), not the main thread, must name that thread's
// slot: "guest: STOP data abort at pc 0x<pc> (guest code), address 0x00000010, lr 0x<lr>,
// thread slot 1 (SIGSEGV)" (svc.cpp on_fatal, thread_current_slot_or_none), then exit 139
// (tests/guest/run.sh: the expect-stop line above must be on the STOP line). The thread has
// priority 0x2F, above the main thread's, so it runs before CreateThread returns; reaching PASS
// is the failure.
static uint64_t stack[256];

static void reads_null(uint32_t arg) {
  (void)arg;
  volatile uint32_t* null_based = (volatile uint32_t*)0x10u;   // a field at +0x10 of a null pointer
  CHECK(null_based[0] == 0);
  t_print("thread read through null");
}

void test_main(void) {
  volatile uint32_t* vram = (volatile uint32_t*)0x1F000000u;
  CHECK(vram[0] == 0);
  t_print("VRAM read");
  struct Regs c = {{0x2F, (uint32_t)reads_null, 0, (uint32_t)(stack + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);   // CreateThread, processor -2
  CHECK(c.r[0] == 0);
  PASS("c_thread_null_read");   // reaching this line is the failure
}
