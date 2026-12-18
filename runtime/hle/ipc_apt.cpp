// The applet manager APT:A. The command headers and request/reply layouts are on 3dbrew
// "NS and APT Services" (https://www.3dbrew.org/wiki/NS_and_APT_Services) and each command's
// own page (listed in docs/reference/SOURCES.md). Every command, size and value without an answer
// here stops by name. APT:A is the application service added with 7.0.0-X; the game asks
// for APT:A (NS and APT Services, "APT:A" Service).
// ASSUMPTION: the APT command pages give each request header, but only ReceiveParameter and
// GlanceParameter give their reply header; the other pages say "Header code" without a value.
// Those replies use the command id with the normal and translate word counts of the reply
// fields (3dbrew "IPC", https://www.3dbrew.org/wiki/IPC: bits 0-5 translate words, 6-11
// normal words, 16-31 command id), as srv: does. Flips if a saved page or the game shows
// another header.
#include <string.h>

#include "handles.h"
#include "ipc.h"
#include "svc_handlers.h"
#include "threads.h"

namespace {

// The APT lock: one mutex for the process, made by the first GetLockHandle (3dbrew
// "APT:GetLockHandle", https://www.3dbrew.org/wiki/APT:GetLockHandle: response word 5 is the
// lock handle). APT keeps one reference of its own, so the mutex outlives every game handle.
// ASSUMPTION: the lock is a mutex that starts free, and APT keeps a reference of its own; no
// saved page names its kind, its initial state or APT's own reference; no other applet holds
// it here. Flips if a saved page or the game shows otherwise.
KObject* g_apt_lock = nullptr;

// The two events Initialize makes, with APT holding one reference to each.
// ASSUMPTION: both events are STICKY; the notification event starts clear because no
// notification is queued, and the resume event starts signalled because the page says it is
// triggered at start of execution. No saved page gives their reset type; flips if a saved page
// or the game shows ONESHOT or another initial state for the notification event.
KObject* g_notification = nullptr;
KObject* g_resume = nullptr;

// Enable was answered (once). g_parameter is the start parameter Initialize leaves for
// ReceiveParameter: command 1 COMMAND_WAKEUP from the Home Menu 0x101 (NS and APT Services,
// Command and AppIDs), no data and no handle (3dbrew "APT:ReceiveParameter",
// https://www.3dbrew.org/wiki/APT:ReceiveParameter).
bool g_enabled = false;
bool g_parameter = false;

// SetApplicationCpuTimeLimit's value; GetApplicationCpuTimeLimit stops before it is set.
bool g_cpu_time_set = false;
uint32_t g_cpu_time_limit = 0;

KObject* apt_event(uint32_t signalled) {
  KObject* e = object_new(ObjKind::event);
  e->a = kResetSticky;
  e->b = signalled;
  object_retain(e);
  return e;
}

}  // namespace

void apt_request(uint32_t* cmd) {
  switch (cmd[0]) {
    case 0x00010040: {  // GetLockHandle (3dbrew "APT:GetLockHandle")
      // Request word 1 is Flags; the page does not say what a flag does. The game sends 0.
      if (cmd[1] != 0) hle_stop("APT:A GetLockHandle flags 0x%08x", unsigned(cmd[1]));
      if (g_apt_lock == nullptr) {
        g_apt_lock = object_new(ObjKind::mutex);
        object_retain(g_apt_lock);
      }
      cmd[0] = ipc_header(1, 3, 2);
      cmd[1] = 0;               // result
      cmd[2] = 0;               // AppletAttr: AppletPos POS_APP 0, no other bit
      cmd[3] = 0;               // APT state: no power button, no order to close
      cmd[4] = 0;               // translation descriptor 0x0: one handle, copied
      cmd[5] = handle_open(g_apt_lock);
      return;
    }
    case 0x00020080: {  // Initialize (3dbrew "APT:Initialize")
      // Request word 1 is AppID, word 2 AppletAttr. The game sends 0x300, "Application"
      // (NS and APT Services, AppIDs), and 0, POS_APP. What NS does with other values, beyond
      // the svcBreak cases the page names, is on no saved page.
      if (cmd[1] != 0x300 || cmd[2] != 0)
        hle_stop("APT:A Initialize AppID 0x%08x AppletAttr 0x%08x", unsigned(cmd[1]),
                 unsigned(cmd[2]));
      if (g_notification != nullptr) hle_stop("APT:A Initialize a second time");
      g_notification = apt_event(0);
      g_resume = apt_event(1);
      g_parameter = true;
      cmd[0] = ipc_header(2, 1, 3);
      cmd[1] = 0;               // result
      cmd[2] = 0x04000000;      // translation descriptor: two handles, copied
      cmd[3] = handle_open(g_notification);
      cmd[4] = handle_open(g_resume);
      return;
    }
    case 0x00030040: {  // Enable (3dbrew "APT:Enable")
      // Request word 1 is AppletAttr; the game sends 0 once, after Initialize.
      if (g_notification == nullptr) hle_stop("APT:A Enable before Initialize");
      if (cmd[1] != 0) hle_stop("APT:A Enable AppletAttr 0x%08x", unsigned(cmd[1]));
      if (g_enabled) hle_stop("APT:A Enable a second time");
      g_enabled = true;
      cmd[0] = ipc_header(3, 1, 0);
      cmd[1] = 0;               // result
      return;
    }
    case 0x00430040:  // NotifyToWait (3dbrew "APT:NotifyToWait")
      // Word 1 is an AppID. The page calls this a stub in NS that does nothing and always
      // returns 0.
      cmd[0] = ipc_header(0x43, 1, 0);
      cmd[1] = 0;               // result
      return;
    case 0x003E0080:  // ReplySleepQuery (3dbrew "APT:ReplySleepQuery")
      // Word 1 is the AppID, word 2 QueryReply: 0 REPLY_REJECT, 1 REPLY_ACCEPT, 2 REPLY_LATER
      // (NS and APT Services, QueryReply). The game sends AppID 0x300 and QueryReply 0 on a
      // fresh session.
      if (cmd[1] != 0x300 || cmd[2] > 2)
        hle_stop("APT:A ReplySleepQuery AppID 0x%08x reply %u", unsigned(cmd[1]),
                 unsigned(cmd[2]));
      // The page gives only "Header code" for the reply, so this follows the file's header
      // ASSUMPTION above: ipc_header(command, 1, 0).
      // ASSUMPTION: NS accepts ReplySleepQuery with no SLEEP_QUERY outstanding and does
      // nothing with it; nothing in this port queues a sleep query yet. The saved
      // APT:ReplySleepQuery page gives only the request/reply layout, and Okarina's reference
      // comment carries the same assumption; flips if a saved page or the game shows otherwise.
      cmd[0] = ipc_header(0x3E, 1, 0);
      cmd[1] = 0;               // result
      return;
    case 0x000D0080:    // ReceiveParameter (3dbrew "APT:ReceiveParameter")
    case 0x000E0080: {  // GlanceParameter (3dbrew "APT:GlanceParameter")
      // Word 1 is the AppID, word 2 the parameter size the caller takes (max 0x1000), and at
      // +0x100 the static buffer descriptor (size << 14) | 2 and its address. The game sends
      // 0x300 and 0x1000.
      const bool glance = cmd[0] == 0x000E0080;
      const char* name = glance ? "GlanceParameter" : "ReceiveParameter";
      const uint32_t* buffer = cmd + 0x100 / 4;
      if (cmd[1] != 0x300) hle_stop("APT:A %s AppID 0x%08x", name, unsigned(cmd[1]));
      if (cmd[2] > 0x1000 || buffer[0] != ((cmd[2] << 14) | 2))
        hle_stop("APT:A %s size 0x%08x descriptor 0x%08x", name, unsigned(cmd[2]),
                 unsigned(buffer[0]));
      // Without a parameter the command returns an error; which one, the page does not say.
      if (!g_parameter) hle_stop("APT:A %s with no parameter", name);
      // GlanceParameter does not clear the parameter (except for command 8 or 9, which this
      // port never sends).
      if (!glance) g_parameter = false;
      cmd[0] = glance ? 0x000E0104 : 0x000D0104;
      cmd[1] = 0;               // result
      cmd[2] = 0x101;           // sender: Home Menu (NS and APT Services, AppIDs)
      cmd[3] = 1;               // COMMAND_WAKEUP (NS and APT Services, Command)
      cmd[4] = 0;               // actual parameter size: no data, nothing copied
      cmd[5] = glance ? 0 : 0x10;   // 0x0 (Glance), move handle descriptor (Receive)
      cmd[6] = 0;               // no handle
      cmd[7] = 2;               // static buffer descriptor of 0 bytes
      cmd[8] = buffer[1];       // the caller's buffer, left untouched
      return;
    }
    case 0x004B00C2: {  // AppletUtility (3dbrew "APT:AppletUtility")
      // Word 1 is the utility, 2 the input size, 3 the output size, 4 the descriptor
      // (input size << 14) | 0x402, 5 the input; at +0x100 the output's static buffer
      // descriptor (output size << 14) | 2 and its address. The page lists utility 4
      // SleepIfShellClosed, 6 TryLockTransition and 7 UnlockTransition. In a run of
      // this game it sent utility 7 with transition 0x10 and utility 4 with a 1-byte 0. Utility
      // 7 with 0x14 and 1 and utility 6 with 1 come with the imported handler and its tests;
      // this game has not been seen to send them.
      const uint32_t* out = cmd + 0x100 / 4;
      const uint32_t utility = cmd[1], in_size = cmd[2], out_size = cmd[3];
      uint32_t value = 0;
      if (!((utility == 7 && in_size == 4) || (utility == 6 && in_size == 4) ||
            (utility == 4 && in_size == 1)) ||
          out_size != 1 || cmd[4] != ((in_size << 14) | 0x402) ||
          out[0] != ((out_size << 14) | 2))
        hle_stop("APT:A AppletUtility %u input 0x%x output 0x%x", unsigned(utility),
                 unsigned(in_size), unsigned(out_size));
      if (!guest_range_ok(cmd[5], in_size))
        hle_stop("APT:A AppletUtility input at 0x%08x: not guest memory", unsigned(cmd[5]));
      memcpy(&value, reinterpret_cast<const void*>(cmd[5]), in_size);   // may be unaligned
      const bool accepted =
          (utility == 7 && (value == 0x14 || value == 1 || value == 0x10)) ||
          (utility == 6 && value == 1) || (utility == 4 && value == 0);
      if (!accepted)
        hle_stop("APT:A AppletUtility %u value 0x%08x", unsigned(utility), unsigned(value));
      if (utility == 6) {
        // The page gives utility 6 as "bool TryLockTransition(u32 transition)"; the bool is
        // the one output byte. No page gives a model of transition locks, and no other applet
        // exists here to hold one.
        // ASSUMPTION: TryLockTransition of transition 1 succeeds (true) for the application
        // and nothing about the lock is kept; flips if the system is seen to answer false, or
        // the game is seen to rely on the lock staying held.
        if (!guest_range_ok(out[1], 1))
          hle_stop("APT:A AppletUtility output at 0x%08x: not guest memory", unsigned(out[1]));
        *reinterpret_cast<uint8_t*>(out[1]) = 1;
      }
      // Utilities 4 and 7 are void on the page, so nothing is written to their output.
      cmd[0] = ipc_header(0x4B, 2, 0);
      cmd[1] = 0;               // result
      cmd[2] = 0;               // Applet Result
      return;
    }
    case 0x01010000:     // GetTargetPlatform (3dbrew "APT:GetTargetPlatform")
      // Response word 2 is u8 Target Platform, 0 = Old 3DS and 1 = New 3DS. This port shows
      // the game an Old3DS (docs/titles/msr.md section 8), so word 2 is 0.
      cmd[0] = ipc_header(0x101, 2, 0);
      cmd[1] = 0;               // result
      cmd[2] = 0;               // Old 3DS
      return;
    case 0x00550040:  // SetScreenCapturePostPermission
                      // (3dbrew "APT:SetScreenCapturePostPermission")
      // Request word 1 is the Miiverse screenshot permission: the page lists 1 (no explicit
      // setting), 2 (enabled) and 3 (disabled); the game sends 0.
      if (cmd[1] > 3)
        hle_stop("APT:A SetScreenCapturePostPermission permission %u", unsigned(cmd[1]));
      // ASSUMPTION: the game's 0 is accepted and changes nothing; flips if a saved page gives 0 another meaning or the game reads a failure.
      cmd[0] = ipc_header(0x55, 1, 0);
      cmd[1] = 0;               // result
      return;
    case 0x004F0080:  // SetApplicationCpuTimeLimit
                      // (3dbrew "APT:SetApplicationCpuTimeLimit")
      // Request word 1 must be 1 (even with 9.0.0-20), word 2 a percentage from 5 to 89;
      // the response is the result only. The page says the maximum also depends on the
      // ExHeader. Its byte for this title is 0x9E (docs/titles/msr.md section 4): 30 and bit 7,
      // which no saved page explains. The game sends 30. A percentage above 30 stops, since
      // the system may refuse it.
      if (cmd[1] != 1)
        hle_stop("APT:A SetApplicationCpuTimeLimit index 0x%08x", unsigned(cmd[1]));
      if (cmd[2] < 5 || cmd[2] > 30)
        hle_stop("APT:A SetApplicationCpuTimeLimit percentage %u", unsigned(cmd[2]));
      g_cpu_time_limit = cmd[2];
      g_cpu_time_set = true;
      cmd[0] = ipc_header(0x4F, 1, 0);
      cmd[1] = 0;               // result
      return;
    case 0x00500040:  // GetApplicationCpuTimeLimit
                      // (3dbrew "APT:GetApplicationCpuTimeLimit")
      // Request word 1 is 1; response word 2 is the syscore CPU time percentage.
      if (cmd[1] != 1)
        hle_stop("APT:A GetApplicationCpuTimeLimit index 0x%08x", unsigned(cmd[1]));
      if (!g_cpu_time_set)
        hle_stop("APT:A GetApplicationCpuTimeLimit before SetApplicationCpuTimeLimit");
      cmd[0] = ipc_header(0x50, 2, 0);
      cmd[1] = 0;               // result
      cmd[2] = g_cpu_time_limit;
      return;
    default:
      hle_stop("service APT:A command 0x%08x", unsigned(cmd[0]));
  }
}
