// The NFC service "nfc:u", answered as a console with no NFC hardware of its own whose NFC
// Reader/Writer is not there: the game starts the communication, polls it, shows its own
// message and shuts the service down when the player leaves. No tag is ever seen.
// Command headers and replies are on 3dbrew "NFC Services"
// (https://www.3dbrew.org/wiki/NFC_Services): Initialize 0x00010040, Shutdown 0x00020040,
// StartCommunication 0x00030000, StopCommunication 0x00040000, GetTagInRangeEvent
// 0x000B0000, GetTagOutOfRangeEvent 0x000C0000 and CommunicationGetStatus 0x000F0000, whose
// status 1 is the attempt to reach the adapter of an Old 3DS. The fetched pages are listed in
// docs/reference/SOURCES.md. Any other command stops by name.
#include "handles.h"
#include "ipc.h"
#include "svc_handlers.h"

namespace {
// ASSUMPTION: one CommunicationGetStatus takes 1 ms of the caller's time. The game asks
// again at once and without a sleep for as long as the answer is 1 (the loop at 0x0016dfc4),
// so with no time passing here no other thread would ever run; on the host the frames stopped
// at the menu without it. Flips if a saved page or a trace shows how long the call takes.
constexpr int64_t kStatusNs = 1000000;
}  // namespace

int64_t nfc_request(uint32_t* cmd) {
  switch (cmd[0]) {
    case 0x00010040:  // Initialize; word 1 is the type
      // The game asks for type 2 (measured on the host, opening its amiibo menu).
      if ((cmd[1] & 0xffu) != 2) hle_stop("nfc:u Initialize type %u", unsigned(cmd[1] & 0xffu));
      break;
    case 0x00020040:  // Shutdown; its parameter changes nothing here
    case 0x00030000:  // StartCommunication
      break;
    case 0x00040000:  // StopCommunication
      // ASSUMPTION: success although nothing was started (the game calls it once before
      // StartCommunication); flips if a saved page gives a result for that.
      break;
    case 0x000B0000:    // GetTagInRangeEvent
    case 0x000C0000: {  // GetTagOutOfRangeEvent
      // An event that nothing ever signals: there is no tag to come or go. The reply moves a
      // copy of the handle in word 3.
      const uint32_t id = cmd[0] >> 16;
      cmd[0] = ipc_header(id, 1, 2);
      cmd[1] = 0;
      cmd[2] = 0;  // translate descriptor: one handle, copied
      cmd[3] = handle_open(object_new(ObjKind::event));
      return 0;
    }
    case 0x000F0000:  // CommunicationGetStatus
      // ASSUMPTION: the attempt never ends, neither in success (2) nor in an error, so the
      // game keeps its message that asks for the adapter until the player leaves; flips if a
      // saved page shows that a console without the adapter gives up, and with which result.
      cmd[0] = ipc_header(0x000F, 2, 0);
      cmd[1] = 0;
      cmd[2] = 1;
      return kStatusNs;
    default:
      hle_stop("service nfc:u command 0x%08x", unsigned(cmd[0]));
  }
  cmd[0] = ipc_header(cmd[0] >> 16, 1, 0);
  cmd[1] = 0;
  return 0;
}
