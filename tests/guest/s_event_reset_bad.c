// expect-stop: CreateEvent reset type 3
#include "guest_test.h"
// A reset type past PULSE (2) names no reset type at all (3dbrew "SVC",
// https://www.3dbrew.org/wiki/SVC, enum ResetType: ONESHOT, STICKY, PULSE), so it stops like
// PULSE does: svc_create_event accepts exactly 0 and 1, not "everything except 2".
void test_main(void) {
  struct Regs e = {{0, 3, 0, 0, 0, 0}};
  svc_call(0x17, &e);
  PASS("s_event_reset_bad");    // reaching this line is the failure
}
