// The requests the game sends to nfc:u when its amiibo menu is opened and left, in that order
// (measured on the host), answered as a console whose NFC adapter is not there.
#include "nfc_test.h"

static uint64_t tick(void) {
  struct Regs r = {{0, 0, 0, 0, 0, 0}};
  svc_call(0x28, &r);  // GetSystemTick
  return ((uint64_t)r.r[1] << 32) | r.r[0];
}

// GetTagInRangeEvent or GetTagOutOfRangeEvent: a copied handle of an event that stays unset.
static void tag_event(uint32_t session, uint32_t header) {
  uint32_t* cmd = t_cmd();
  nfc_request(session, header, 0);
  CHECK(cmd[0] == ((header & 0xFFFF0000u) | 0x42u));  // one normal word, two translate words
  CHECK(cmd[1] == 0);
  CHECK(cmd[2] == 0);
  CHECK(cmd[3] != 0);
  struct Regs w = {{0, 0, 0, 0, 0, 0}};
  w.r[0] = cmd[3];
  svc_call(0x24, &w);             // WaitSynchronization1 with timeout 0
  CHECK(w.r[0] == 0x09401BFEu);   // the wait timed out
}

void test_main(void) {
  const uint32_t session = nfc_open_session();
  uint32_t* cmd = t_cmd();

  nfc_request(session, 0x00010040u, 2);  // Initialize, type 2
  CHECK(cmd[0] == 0x00010040u);
  CHECK(cmd[1] == 0);
  tag_event(session, 0x000B0000u);
  tag_event(session, 0x000C0000u);
  nfc_request(session, 0x00040000u, 0);  // StopCommunication
  CHECK(cmd[0] == 0x00040040u);
  CHECK(cmd[1] == 0);
  nfc_request(session, 0x00030000u, 0);  // StartCommunication
  CHECK(cmd[0] == 0x00030040u);
  CHECK(cmd[1] == 0);

  // CommunicationGetStatus stays at 1, "attempting", and each call takes the caller 1 ms of the
  // virtual clock (268,111 ticks at 268,111,856 per second).
  for (int i = 0; i < 3; i++) {
    const uint64_t before = tick();
    nfc_request(session, 0x000F0000u, 0);
    CHECK(cmd[0] == 0x000F0080u);
    CHECK(cmd[1] == 0);
    CHECK(cmd[2] == 1);
    CHECK(tick() - before >= 268111u);
  }

  nfc_request(session, 0x00020040u, 2);  // Shutdown
  CHECK(cmd[0] == 0x00020040u);
  CHECK(cmd[1] == 0);

  PASS("nfc");
}
