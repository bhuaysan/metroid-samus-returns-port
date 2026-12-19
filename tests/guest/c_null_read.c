// expect-stop: (guest code), address 0x00000010, lr 0x
// expect-pc-in: test_main
#include "guest_test.h"

// A read through null (a field at +0x10 of a null pointer) is a data abort and must end with a
// named line before the signal kills the process: "guest: STOP data abort at pc 0x<pc>
// (guest code), address 0x00000010, lr 0x<lr>, thread slot 0 (SIGSEGV)", then exit 139
// (svc.cpp on_fatal). The VRAM read first is the c_ programs' common line; reaching PASS is the
// failure.
void test_main(void) {
  volatile uint32_t* vram = (volatile uint32_t*)0x1F000000u;
  CHECK(vram[0] == 0);
  t_print("VRAM read");
  volatile uint32_t* null_based = (volatile uint32_t*)0x10u;   // a field at +0x10 of a null pointer
  CHECK(null_based[0] == 0);
  PASS("c_null_read");
}
