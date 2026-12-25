// The requests the game sends to nfc:u when its amiibo menu is opened and left, in that order
// (measured on the host), answered as a console whose NFC adapter is not there.
#include "nfc_test.h"
#include "vblank_test.h"

static void check_unset(uint32_t event) {
  struct Regs w = {{0, 0, 0, 0, 0, 0}};
  w.r[0] = event;
  svc_call(0x24, &w);             // WaitSynchronization1 with timeout 0
  CHECK(w.r[0] == 0x09401BFEu);   // the wait timed out
}

// GetTagInRangeEvent or GetTagOutOfRangeEvent: a copied handle of an event that stays unset.
static uint32_t tag_event(uint32_t session, uint32_t header) {
  uint32_t* cmd = t_cmd();
  nfc_request(session, header, 0);
  CHECK(cmd[0] == ((header & 0xFFFF0000u) | 0x42u));  // one normal word, two translate words
  CHECK(cmd[1] == 0);
  CHECK(cmd[2] == 0);
  CHECK(cmd[3] != 0);
  const uint32_t event = cmd[3];
  check_unset(event);
  return event;
}

void test_main(void) {
  // Keep the session open across VBlanks so state_services.sh can resume a status poll.
  uint32_t relay;
  vb_setup(&relay, 1, 1);
  const uint32_t session = nfc_open_session();
  uint32_t* cmd = t_cmd();

  nfc_request(session, 0x00010040u, 2);  // Initialize, type 2
  CHECK(cmd[0] == 0x00010040u);
  CHECK(cmd[1] == 0);
  const uint32_t in = tag_event(session, 0x000B0000u);
  const uint32_t out = tag_event(session, 0x000C0000u);
  nfc_request(session, 0x00040000u, 0);  // StopCommunication
  CHECK(cmd[0] == 0x00040040u);
  CHECK(cmd[1] == 0);
  nfc_request(session, 0x00030000u, 0);  // StartCommunication
  CHECK(cmd[0] == 0x00030040u);
  CHECK(cmd[1] == 0);

  // CommunicationGetStatus stays at 1, "attempting", and each call takes the caller 1 ms of the
  // virtual clock (268,111 ticks at 268,111,856 per second).
  // Forty polls span two VBlank pairs at the guest clock rate.
  for (int i = 0; i < 40; i++) {
    const uint64_t before = vb_tick();
    nfc_request(session, 0x000F0000u, 0);
    CHECK(cmd[0] == 0x000F0080u);
    CHECK(cmd[1] == 0);
    CHECK(cmd[2] == 1);
    CHECK(vb_tick() - before >= 268111u);
  }

  check_unset(in);
  check_unset(out);
  nfc_request(session, 0x00020040u, 2);  // Shutdown
  CHECK(cmd[0] == 0x00020040u);
  CHECK(cmd[1] == 0);

  PASS("nfc");
}
