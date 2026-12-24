// svc 0x2D ConnectToPort and 0x32 SendSyncRequest.
// Registers: 3dbrew "Kernel ABI" (https://www.3dbrew.org/wiki/Kernel_ABI): ConnectToPort takes
// the port name pointer in r1 and returns the session handle in r1; SendSyncRequest takes the
// session handle in r0 and returns a result in r0. The request and reply travel in the calling
// thread's thread-local block at +0x80 (3dbrew "IPC", https://www.3dbrew.org/wiki/IPC, and
// "Thread Local Storage", https://www.3dbrew.org/wiki/Thread_Local_Storage). These pages are
// listed in docs/reference/SOURCES.md.
#include "handles.h"
#include "ipc.h"
#include "svc_handlers.h"
#include "threads.h"

// ConnectToPort results from 3dbrew "SVC" (https://www.3dbrew.org/wiki/SVC, kernel error-codes;
// listed in docs/reference/SOURCES.md): 0xD88007FA when no KObjectName matches the port name,
// 0xE0E01BF5 when an invalid address is used.
constexpr uint32_t kResultPortNotFound = 0xD88007FA;
constexpr uint32_t kResultInvalidAddress = 0xE0E01BF5;

// svc 0x2D ConnectToPort. In: r1 pointer to the port name. Out: r0 result, r1 session handle.
// Only the global port srv: is answered; every other name stops by name.
// ASSUMPTION: a port name is at most 11 characters (12 bytes with the zero terminator), so a
// buffer with no zero in its first 12 bytes names no port; flips if a saved page or the game
// shows a longer name.
void svc_connect_to_port(GuestCpu* cpu) {
  char name[12];
  uint32_t len = 0;
  bool terminated = false;
  while (len < 12) {
    if (!guest_range_ok(cpu->r[1] + len, 1)) {  // a byte of the name is unreadable
      cpu->r[0] = kResultInvalidAddress;
      return;
    }
    const char c = *reinterpret_cast<const char*>(cpu->r[1] + len);
    if (c == 0) {
      terminated = true;
      break;
    }
    name[len++] = c;
  }
  if (!terminated) {  // no zero within 12 bytes: no port has this name
    cpu->r[0] = kResultPortNotFound;
    return;
  }
  if (len == 4 && __builtin_memcmp(name, "srv:", 4) == 0) {
    KObject* s = object_new(ObjKind::session);
    s->a = kServiceSrv;
    cpu->r[1] = handle_open(s);
    cpu->r[0] = kResultSuccess;
    return;
  }
  // name holds no zero terminator: print exactly the len characters read (len < 12 here).
  hle_stop("ConnectToPort '%.*s'", static_cast<int>(len), name);
}

// svc 0x32 SendSyncRequest. In: r0 session handle; request at thread-local block +0x80.
// Out: r0 result; reply in the same place.
void svc_send_sync_request(GuestCpu* cpu) {
  KObject* s = handle_get(cpu->r[0], ObjKind::session);
  if (s == nullptr) {
    cpu->r[0] = kResultInvalidHandle;
    return;
  }
  uint32_t* cmd = reinterpret_cast<uint32_t*>(cpu->guest_tls + 0x80);
  int64_t sleep_ns = 0;
  switch (s->a) {
    case kServiceSrv:
      srv_request(cmd);
      break;
    case kServiceAptU:
      apt_request(cmd);
      break;
    case kServiceFsUser:
      fs_request(cmd);
      break;
    case kServiceGsp:
      gsp_request(cmd);
      break;
    case kServiceDsp:
      dsp_request(cmd);
      break;
    case kServiceCfg:
      cfg_request(cmd);
      break;
    case kServiceHid:
      hid_request(cmd);
      break;
    case kServiceNdm:
      ndm_request(cmd);
      break;
    case kServiceNfc:
      sleep_ns = nfc_request(cmd);
      break;
    case kServiceY2r:
      y2r_request(cmd);
      break;
    case kServiceFsFile:
      fs_file_request(s, cmd);
      break;
    case kServiceFsDir:
      fs_dir_request(s, cmd);
      break;
    default:
      hle_stop("service %s command 0x%08x", service_name(s->a), unsigned(cmd[0]));
  }
  cpu->r[0] = kResultSuccess;
  if (sleep_ns > 0) threads_sleep(sleep_ns);
}
