// expect-stop: notification 1 before APT Initialize
#include "apt_home_test.h"
// A HOME line (s_apt_notify_early.input, "2 HOME") before the game's APT Initialize: there is
// no notification event to signal, and what the system does then is on no page.
void test_main(void) {
  ah_setup(0);
  for (;;) vb_wait(vb_done);
}
