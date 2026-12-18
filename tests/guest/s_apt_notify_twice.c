// expect-stop: notification 3 while notification 1 is not inquired yet
#include "apt_home_test.h"
// A second notification (s_apt_notify_twice.input: "2 HOME", "3 SLEEP") while the first is
// still queued, not asked for with InquireNotification: one at a time (apt_notify).
void test_main(void) {
  ah_setup(1);
  for (;;) vb_wait(vb_done);
}
