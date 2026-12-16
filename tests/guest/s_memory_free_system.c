// expect-stop: ControlMemory free outside the heap 0x1ff80000+0x00002000
#include "guest_test.h"
void test_main(void) {
  struct Regs a = {{1, 0x1FF80000u, 0, 0x2000, 0, 0}};   // the two system pages the loader mapped
  svc_call(0x01, &a);
  PASS("s_memory_free_system");   // reaching this line is the failure
}
