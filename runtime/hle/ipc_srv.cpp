// The service manager "srv:".
// The request headers are listed on 3dbrew "Services" (https://www.3dbrew.org/wiki/Services):
// 0x00010002 RegisterClient, 0x00020000 EnableNotification and 0x00050100 GetServiceHandle.
// GetServiceHandle takes the 8-byte service name in words 1-2 and its length in word 3
// (3dbrew "SRV:GetServiceHandle", https://www.3dbrew.org/wiki/SRV:GetServiceHandle).
// EnableNotification replies with the semaphore handle in word 3 after the copy-handle
// descriptor in word 2 (3dbrew "SRV:EnableNotification",
// https://www.3dbrew.org/wiki/SRV:EnableNotification).
// A service name is at most 8 characters (3dbrew "Services API",
// https://www.3dbrew.org/wiki/Services_API). These pages are listed in
// docs/reference/SOURCES.md.
// ASSUMPTION: the SRV pages name the reply header without its value; each reply uses the request's
// command id with one normal word (the result) and, where a handle is returned, two translate
// words (the descriptor in word 2 and the handle in word 3; the sizes count words, 3dbrew "IPC",
// https://www.3dbrew.org/wiki/IPC). SRV:GetServiceHandle leaves word 2 out; it is 0 here, as in
// EnableNotification. Flips if a saved page or the game shows another header or descriptor.
#include "handles.h"
#include "ipc.h"
#include "svc_handlers.h"

namespace {

// The services GetServiceHandle answers; each service ticket adds its entry and handler. A null
// name ends the table.
struct ServiceEntry {
  const char* name;
  uint32_t length;
  ServiceId id;
};

constexpr ServiceEntry kServices[] = {
    {"APT:A", 5, kServiceAptU},
    {"fs:USER", 7, kServiceFsUser},
    {"gsp::Gpu", 8, kServiceGsp},
    {"dsp::DSP", 8, kServiceDsp},
    {"cfg:u", 5, kServiceCfg},
    {"hid:USER", 8, kServiceHid},
    {"ndm:u", 5, kServiceNdm},
    {"y2r:u", 5, kServiceY2r},
    {"nfc:u", 5, kServiceNfc},
    {nullptr, 0, kServiceSrv},
};

}  // namespace

const char* service_name(uint32_t id) {
  switch (id) {
    case kServiceSrv:
      return "srv:";
    case kServiceAptU:
      return "APT:A";
    case kServiceFsUser:
      return "fs:USER";
    case kServiceGsp:
      return "gsp::Gpu";
    case kServiceDsp:
      return "dsp::DSP";
    case kServiceCfg:
      return "cfg:u";
    case kServiceHid:
      return "hid:USER";
    case kServiceNdm:
      return "ndm:u";
    case kServiceY2r:
      return "y2r:u";
    case kServiceNfc:
      return "nfc:u";
    case kServiceErrF:
      return "err:f";
    default:
      return "?";
  }
}

void srv_request(uint32_t* cmd) {
  switch (cmd[0]) {
    case 0x00010002:  // RegisterClient
      cmd[0] = ipc_header(1, 1, 0);
      cmd[1] = 0;
      return;
    case 0x00020000: {  // EnableNotification: reply word 2 copy-handle descriptor, word 3 semaphore handle
      // ASSUMPTION: nothing publishes a notification yet, so the semaphore's count (KObject::b)
      // starts at 0 and stays there; a waiter on it blocks; flips if a notification source is
      // added.
      KObject* n = object_new(ObjKind::semaphore);
      n->b = 0;
      const uint32_t h = handle_open(n);
      cmd[0] = ipc_header(2, 1, 2);
      cmd[1] = 0;
      cmd[2] = 0;
      cmd[3] = h;
      return;
    }
    case 0x00050100: {  // GetServiceHandle: cmd[1..2] is the name, cmd[3] its length (SRV:GetServiceHandle)
      const uint32_t length = cmd[3];
      if (length == 0 || length > 8) {
        hle_stop("GetServiceHandle name length %u", unsigned(length));
      }
      // An entry matches only when its own length equals `length` AND those `length` bytes
      // are equal: the bytes after the name are leftovers, not zeros, and a prefix of a
      // known name is not that name.
      const char* name = reinterpret_cast<const char*>(&cmd[1]);
      for (const ServiceEntry& e : kServices) {
        if (e.name == nullptr) continue;
        if (e.length != length || __builtin_memcmp(e.name, name, length) != 0) continue;
        KObject* s = object_new(ObjKind::session);
        s->a = e.id;
        cmd[0] = ipc_header(5, 1, 2);
        cmd[1] = 0;
        cmd[2] = 0;
        cmd[3] = handle_open(s);
        return;
      }
      hle_stop("GetServiceHandle '%.*s'", int(length), name);
    }
    default:
      hle_stop("service srv: command 0x%08x", unsigned(cmd[0]));
  }
}
