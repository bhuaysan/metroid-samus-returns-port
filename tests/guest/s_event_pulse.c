// expect-stop: CreateEvent reset type 2
#include "guest_test.h"
// Reset type 2 (PULSE) is not implemented; only ONESHOT (0) and STICKY (1) are. 3dbrew "SVC"
// (https://www.3dbrew.org/wiki/SVC), enum ResetType, says it is unknown whether PULSE is a valid
// reset type for events.
void test_main(void) {
  struct Regs e = {{0, 2, 0, 0, 0, 0}};
  svc_call(0x17, &e);
  PASS("s_event_pulse");        // reaching this line is the failure
}
