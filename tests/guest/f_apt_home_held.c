// frames: 5
#include "apt_home_test.h"

// A script's HOME line leaves the buttons, the circle pad and the touch as the line before left
// them. The script (f_apt_home_held.input) holds A, the circle pad at (50, -60) and a touch at
// (10, 20) from pair 2 and has "3 HOME" at pair 3. HID's sections are written in the idle of
// every pair before any thread runs, so after main has counted pair k the entry of pair k is
// there (index k - 1). A thread at priority 0x2F takes the notification, as f_apt_notify's does.
#define XY(x, y) ((uint32_t)(uint16_t)(int16_t)(x) | (uint32_t)(uint16_t)(int16_t)(y) << 16)
static volatile uint32_t frame, n, value, at;
static uint64_t stack[256];

static void notified(uint32_t arg) {
  (void)arg;
  for (;;) {
    vb_wait(ah_notification);
    ah_clear(ah_notification);
    uint32_t* cmd = t_cmd();
    cmd[0] = 0x000B0040u; cmd[1] = 0x300;             // InquireNotification
    CHECK(ah_send() == 0);
    CHECK(cmd[0] == 0x000B0080u && cmd[1] == 0);
    value = cmd[2];
    at = frame;
    n = n + 1;
  }
}

void test_main(void) {
  ah_setup(1);
  struct Regs t = {{0x2F, (uint32_t)notified, 0, (uint32_t)(stack + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &t);                                 // CreateThread
  CHECK(t.r[0] == 0);
  const volatile uint32_t* shared = (const volatile uint32_t*)0x10002000u;
  const volatile uint8_t* touch = (const volatile uint8_t*)0x10002000u + 0xA8;
  while (frame < 4) {
    vb_wait(vb_done);
    frame = frame + 1;
    const uint32_t k = frame, index = (k - 1) & 7;
    CHECK(shared[0x10 / 4] == index);
    const volatile uint32_t* entry = shared + (0x28 + 0x10 * index) / 4;
    const volatile uint8_t* item = touch + 0x20 + 8 * index;
    if (k < 2) continue;
    CHECK(shared[0x1C / 4] == 0x1);                   // A, still held at and after the HOME
    CHECK((entry[0] & 0xFFF) == 0x1);
    if (k > 2) CHECK(entry[1] == 0 && entry[2] == 0); // nothing pressed or released since
    CHECK(entry[3] == XY(50, -60));                   // the circle pad where line 2 put it
    CHECK(item[0] == 10 && item[1] == 0 && item[2] == 20 && item[3] == 0 && item[4] == 1);
  }
  CHECK(n == 1 && value == 1 && at == 2);             // the HOME, in the idle of pair 3
  PASS("apt_home_held");
  for (;;) vb_wait(vb_done);
}
