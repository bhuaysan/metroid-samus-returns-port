// expect-stop: CreateMutex initially locked 0x00000001
// Only an initially unlocked mutex (r1 == 0) is implemented: no saved page gives the semantics
// of an initially locked mutex, and the game's only CreateMutex site sends 0
// (docs/titles/msr.md, section 11). Any other value must stop by name.
#include "guest_test.h"

void test_main(void) {
  struct Regs a = {{0, 1, 0, 0, 0, 0}};
  svc_call(0x13, &a);                                 // CreateMutex, initially locked
  PASS("s_create_mutex_locked");   // reaching this line is the failure
}
