// The network daemon manager "ndm:u".
// Command headers, daemon bit masks and their meanings are on 3dbrew "NDM Services"
// (https://www.3dbrew.org/wiki/NDM_Services): SuspendDaemons 0x00060040, SuspendScheduler
// 0x00080040 and OverrideDefaultDaemons 0x00140040. Each request carries one word after the
// header and replies with the header and a result code: SuspendDaemons and
// OverrideDefaultDaemons take a daemon bit mask (3dbrew "NDMU:SuspendDaemons",
// https://www.3dbrew.org/wiki/NDMU:SuspendDaemons, "NDMU:OverrideDefaultDaemons",
// https://www.3dbrew.org/wiki/NDMU:OverrideDefaultDaemons), SuspendScheduler takes 0 to wait for
// completion or 1 to perform in background (3dbrew "NDMU:SuspendScheduler",
// https://www.3dbrew.org/wiki/NDMU:SuspendScheduler). These pages are listed in
// docs/reference/SOURCES.md.
#include "ipc.h"
#include "svc_handlers.h"

void ndm_request(uint32_t* cmd) {
  switch (cmd[0]) {
    case 0x00080040: {  // SuspendScheduler
      // ASSUMPTION: only the low byte of word 1 selects the mode and the bits above it are
      // leftovers; flips if a saved page or the game shows them as part of the mode.
      if ((cmd[1] & 0xffu) != 0) {
        hle_stop("ndm:u SuspendScheduler in background (word 1 0x%08x)", unsigned(cmd[1]));
      }
      cmd[0] = 0x00080040;
      cmd[1] = 0;
      return;
    }
    case 0x00140040:  // OverrideDefaultDaemons
    case 0x00060040: {  // SuspendDaemons
      const uint32_t header = cmd[0];
      const uint32_t mask = cmd[1];
      if ((mask & ~0x0Fu) != 0) {
        hle_stop("ndm:u %s mask 0x%08x",
                 header == 0x00140040u ? "OverrideDefaultDaemons" : "SuspendDaemons",
                 unsigned(mask));
      }
      // ASSUMPTION: both calls answer success and change nothing because no daemon runs here;
      // flips if a saved page or the game reads daemon status.
      cmd[0] = header;
      cmd[1] = 0;
      return;
    }
    default:
      hle_stop("service ndm:u command 0x%08x", unsigned(cmd[0]));
  }
}
