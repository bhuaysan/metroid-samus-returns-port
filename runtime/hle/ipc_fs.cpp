// The file system service "fs:USER".
// The request and reply layouts are on 3dbrew "FS:InitializeWithSdkVersion"
// (https://www.3dbrew.org/wiki/FS:InitializeWithSdkVersion) and "FS:SetPriority"
// (https://www.3dbrew.org/wiki/FS:SetPriority). Both pages give only "Header code" for their
// replies. These pages are listed in docs/reference/SOURCES.md.
// ASSUMPTION: those replies use the request's command id with one normal word (the result) and
// no translate words, ipc_header(command, 1, 0), as srv: does (3dbrew "IPC",
// https://www.3dbrew.org/wiki/IPC); the pages do not give the reply header's value. Flips if a
// saved page or the game shows another header.
#include "ipc.h"
#include "svc_handlers.h"

void fs_request(uint32_t* cmd) {
  switch (cmd[0]) {
    case 0x08610042:  // InitializeWithSdkVersion (3dbrew "FS:InitializeWithSdkVersion")
      // Word 1 is Version; the game sends 0x0b0502c8 (measured in the scratch run). The page
      // states no accepted Version, so another stops.
      if (cmd[1] != 0x0b0502c8u)
        hle_stop("fs:USER InitializeWithSdkVersion version 0x%08x", unsigned(cmd[1]));
      // Word 2 "Must be value 32 (ProcessId Header)" (the page, Request). The request header
      // 0x08610042 has two translate words: this descriptor in word 2 and the ProcessId in
      // word 3, which this port does not translate and the handler must not check.
      if (cmd[2] != 0x20u)
        hle_stop("fs:USER InitializeWithSdkVersion word 2 0x%08x", unsigned(cmd[2]));
      cmd[0] = ipc_header(0x861, 1, 0);
      cmd[1] = 0;  // result
      return;
    case 0x08620040:  // SetPriority (3dbrew "FS:SetPriority")
      // Word 1 is Priority; the game sends 0 (measured in the scratch run). The page states no
      // range or meaning for Priority.
      if (cmd[1] != 0)
        hle_stop("fs:USER SetPriority priority 0x%08x", unsigned(cmd[1]));
      // ASSUMPTION: priority 0 is accepted and changes nothing because no priority scheduler exists here; flips if a saved page or the game shows otherwise.
      cmd[0] = ipc_header(0x862, 1, 0);
      cmd[1] = 0;  // result
      return;
    default:
      hle_stop("service fs:USER command 0x%08x", unsigned(cmd[0]));
  }
}
