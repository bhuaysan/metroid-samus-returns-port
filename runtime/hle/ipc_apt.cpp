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
#include <stdio.h>
#include <string.h>

#include "handles.h"
#include "ipc.h"
#include "state.h"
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

// The two events Initialize makes.
// ASSUMPTION: APT keeps one reference of its own to each Initialize event, so both outlive the
// game's handles; no saved page says so; flips if a run shows an event freed when its handle is
// closed or APT dropping its reference.
// ASSUMPTION: both events are STICKY; the notification event starts clear because no
// notification is queued, and the resume event starts signalled because the page says it is
// triggered at start of execution. No saved page gives their reset type; flips if a saved page
// or the game shows ONESHOT or another initial state for the notification event.
KObject* g_notification = nullptr;
KObject* g_resume = nullptr;

// Enable was answered (once). g_parameter is a parameter waiting for ReceiveParameter: the
// start parameter Initialize leaves there is command 1 COMMAND_WAKEUP from the Home Menu 0x101
// (NS and APT Services, Command and AppIDs), no data and no handle (3dbrew
// "APT:ReceiveParameter", https://www.3dbrew.org/wiki/APT:ReceiveParameter).
// g_parameter_command is the command it carries.
bool g_enabled = false;
bool g_parameter = false;
uint32_t g_parameter_command = 0;

// The notification queued for InquireNotification, 0 while none is (NOTIFICATION_NONE,
// NS and APT Services, "Notification"). One at a time: a second before the first is inquired
// stops (apt_notify), since what NS does then is on no saved page.
uint32_t g_notified = 0;
// A SLEEP_QUERY was notified and not yet answered with ReplySleepQuery.
bool g_sleep_query = false;
// NOTIFICATION_SLEEP_ACCEPTED was queued and ReplySleepNotificationComplete has not come yet.
bool g_sleep_accepted = false;
// PrepareToJumpToHomeMenu was answered and JumpToHomeMenu has not come yet.
bool g_home_prepared = false;
// HOME_BUTTON_1 was notified and the Home Menu's wake-up (11) not yet received: the game is on
// its way to the Home Menu or back (apt_can_notify), and a later notification waits.
// ASSUMPTION: the game answers every HOME_BUTTON_1 by going to the Home Menu (JumpToHomeMenu)
// and receiving its wake-up; flips if a run holds a notification event after a HOME the game
// did not follow - later events would then wait for ever.
bool g_home_away = false;

constexpr uint32_t kHomeMenu = 0x101;   // Home Menu AppID (NS and APT Services, AppIDs)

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

// --- savestates (state.h): every global above, the objects as indices -------------------------
void apt_state_account() {   // APT's own references: its lock and Initialize's two events
  object_account(g_apt_lock);
  object_account(g_notification);
  object_account(g_resume);
}

void apt_state_save(StateApt* s) {
  *s = StateApt{};
  s->lock = state_index(g_apt_lock);
  s->notification = state_index(g_notification);
  s->resume = state_index(g_resume);
  s->enabled = g_enabled;
  s->parameter = g_parameter;
  s->parameter_command = g_parameter_command;
  s->notified = g_notified;
  s->sleep_query = g_sleep_query;
  s->sleep_accepted = g_sleep_accepted;
  s->home_prepared = g_home_prepared;
  s->home_away = g_home_away;
  s->cpu_time_set = g_cpu_time_set;
  s->cpu_time_limit = g_cpu_time_limit;
}

const char* apt_state_check(const StateApt& s, const StateObject* objects, uint32_t n) {
  // Initialize makes both events at once (apt_event: sticky), so both are there or neither;
  // every flag is a bool; the parameter's command and the notification are values this file
  // sets (0, 1, 3, 11; 0, 1, 3, 5, 6).
  const bool events = s.notification != kStateNone && s.resume != kStateNone;
  if (!state_index_ok(s.lock, objects, n, ObjKind::mutex) ||
      !state_index_ok(s.notification, objects, n, ObjKind::event) ||
      !state_index_ok(s.resume, objects, n, ObjKind::event) ||
      (s.notification == kStateNone) != (s.resume == kStateNone) ||
      (events && (objects[s.notification].a != kResetSticky || objects[s.resume].a != kResetSticky)) ||
      s.enabled > 1 || s.parameter > 1 || s.sleep_query > 1 || s.sleep_accepted > 1 ||
      s.home_prepared > 1 || s.home_away > 1 || s.cpu_time_set > 1 ||
      (s.cpu_time_set == 0 && s.cpu_time_limit != 0) ||
      (s.cpu_time_set == 1 && (s.cpu_time_limit < 5 || s.cpu_time_limit > 30)) ||
      (s.parameter_command != 0 && s.parameter_command != 1 && s.parameter_command != 3 &&
       s.parameter_command != 11) ||
      (s.notified != 0 && s.notified != 1 && s.notified != 3 && s.notified != 5 && s.notified != 6))
    return "the APT:U record is malformed";
  return nullptr;
}

void apt_state_load(const StateApt& s, KObject* const* objects) {
  g_apt_lock = state_object(s.lock, objects);
  g_notification = state_object(s.notification, objects);
  g_resume = state_object(s.resume, objects);
  g_enabled = s.enabled != 0;
  g_parameter = s.parameter != 0;
  g_parameter_command = s.parameter_command;
  g_notified = s.notified;
  g_sleep_query = s.sleep_query != 0;
  g_sleep_accepted = s.sleep_accepted != 0;
  g_home_prepared = s.home_prepared != 0;
  g_home_away = s.home_away != 0;
  g_cpu_time_set = s.cpu_time_set != 0;
  g_cpu_time_limit = s.cpu_time_limit;
}

KObject* apt_notify(uint32_t notification) {
  if (g_notification == nullptr)
    hle_stop("notification %u before APT Initialize", unsigned(notification));
  if (g_notified != 0)
    hle_stop("notification %u while notification %u is not inquired yet", unsigned(notification),
             unsigned(g_notified));
  g_notified = notification;
  if (notification == 3) g_sleep_query = true;   // NOTIFICATION_SLEEP_QUERY
  if (notification == 1) g_home_away = true;     // NOTIFICATION_HOME_BUTTON_1
  fprintf(stderr, "guest: APT notification %u (%s)\n", unsigned(notification),
          notification == 1 ? "HOME_BUTTON_1" : notification == 3 ? "SLEEP_QUERY" : "?");
  // APT's own reference keeps it alive after the game closes its handle (ASSUMPTION above).
  return g_notification;
}

bool apt_can_notify() {
  return g_notification != nullptr && !g_parameter && g_notified == 0 && !g_sleep_query &&
         !g_sleep_accepted && !g_home_prepared && !g_home_away;
}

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
      g_parameter_command = 1;  // COMMAND_WAKEUP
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
    case 0x000B0040:  // InquireNotification (3dbrew "APT:InquireNotification")
                      // (https://www.3dbrew.org/wiki/APT:InquireNotification)
      // Word 1 is the AppID; reply word 2 is the notification (NS and APT Services,
      // "Notification"). With none queued this stops: the page gives NOTIFICATION_NONE (0),
      // but what NS does with the request beyond that value is on no saved page.
      if (cmd[1] != 0x300)
        hle_stop("APT:A InquireNotification AppID 0x%08x", unsigned(cmd[1]));
      if (g_notified == 0)
        hle_stop("APT:A InquireNotification with no notification queued");
      cmd[0] = ipc_header(0xB, 2, 0);
      cmd[1] = 0;               // result
      cmd[2] = g_notified;      // the notification (NS and APT Services, "Notification")
      g_notified = 0;           // taken: the next one may be queued
      return;
    case 0x003E0080: {  // ReplySleepQuery (3dbrew "APT:ReplySleepQuery")
      // Word 1 is the AppID, word 2 QueryReply: 0 REPLY_REJECT, 1 REPLY_ACCEPT, 2 REPLY_LATER
      // (NS and APT Services, QueryReply).
      if (cmd[1] != 0x300 || cmd[2] > 2)
        hle_stop("APT:A ReplySleepQuery AppID 0x%08x reply %u", unsigned(cmd[1]),
                 unsigned(cmd[2]));
      if (g_sleep_query && cmd[2] != 1)
        hle_stop("APT:A ReplySleepQuery %u to a sleep query", unsigned(cmd[2]));
      if (g_sleep_query) {
        // REPLY_ACCEPT: the system goes to sleep and tells the application so. ASSUMPTION: NS
        // answers an accepted sleep query with NOTIFICATION_SLEEP_ACCEPTED (5) at once; flips
        // if the system is seen to send something else or nothing.
        g_sleep_query = false;
        if (g_notified != 0)
          hle_stop("APT:A ReplySleepQuery while notification %u is queued", unsigned(g_notified));
        g_notified = 5;
        g_sleep_accepted = true;
        threads_signal(g_notification);
      }
      // ASSUMPTION: NS accepts ReplySleepQuery with no SLEEP_QUERY outstanding and does
      // nothing with it; flips if NS is seen to fail it.
      // The page gives only "Header code" for the reply, so this follows the file's header
      // ASSUMPTION above: ipc_header(command, 1, 0).
      cmd[0] = ipc_header(0x3E, 1, 0);
      cmd[1] = 0;               // result
      return;
    }
    case 0x003F0040:  // ReplySleepNotificationComplete
                      // (3dbrew "APT:ReplySleepNotificationComplete")
                      // (https://www.3dbrew.org/wiki/APT:ReplySleepNotificationComplete)
      // Word 1 is the AppID; the reply is the result. "Signals APT that the given AppID has
      // prepared and is ready for the system to go into sleep mode." The shell opens again at
      // once here: the system sleeps and wakes, and tells the application so. ASSUMPTION: a
      // system whose shell opens at once answers ReplySleepNotificationComplete with
      // NOTIFICATION_SLEEP_AWAKE (6) at once and nothing else; flips if a 3DS is seen to send
      // another notification or a parameter on waking.
      if (cmd[1] != 0x300)
        hle_stop("APT:A ReplySleepNotificationComplete AppID 0x%08x", unsigned(cmd[1]));
      if (!g_sleep_accepted)
        hle_stop("APT:A ReplySleepNotificationComplete with no sleep accepted");
      if (g_notified != 0)
        hle_stop("APT:A ReplySleepNotificationComplete while notification %u is queued",
                 unsigned(g_notified));
      g_sleep_accepted = false;
      g_notified = 6;           // NOTIFICATION_SLEEP_AWAKE
      fprintf(stderr, "guest: APT the shell opens at once: notification 6 (SLEEP_AWAKE)\n");
      threads_signal(g_notification);
      cmd[0] = ipc_header(0x3F, 1, 0);
      cmd[1] = 0;               // result
      return;
    case 0x00090040:  // IsRegistered (3dbrew "APT:IsRegistered")
                      // (https://www.3dbrew.org/wiki/APT:IsRegistered)
      // Word 1 is the AppID; reply word 2 is "u8 output: 0 = not registered, 1 = registered".
      // "An AppID is 'registered' once the process associated with the AppID uses APT:Enable."
      // Only 0x400 and the Home Menu 0x101 are answered: 0x400 is not registered because no
      // applet with that AppID runs here. The Home Menu launched the application and handles
      // its return (NS and APT Services: "Applets returning to home-menu ..."). ASSUMPTION: the
      // Home Menu counts as registered for the application's whole run; flips if a Home Menu is
      // seen to be unregistered while an application runs.
      if (cmd[1] != 0x400 && cmd[1] != kHomeMenu)
        hle_stop("APT:A IsRegistered AppID 0x%08x", unsigned(cmd[1]));
      cmd[2] = cmd[1] == kHomeMenu ? 1 : 0;   // registered
      cmd[0] = ipc_header(9, 2, 0);
      cmd[1] = 0;               // result
      return;
    case 0x00050040:  // GetAppletManInfo (3dbrew "APT:GetAppletManInfo")
                      // (https://www.3dbrew.org/wiki/APT:GetAppletManInfo)
      // Word 1 is an AppletPos; reply words 2-5 are AppletPos, requested AppID, Home Menu
      // AppID and current AppID. POS_NONE is 0xFF as a byte (NS and APT Services, "AppletPos":
      // -1) and the only position answered. ASSUMPTION: the other reply words, which no page
      // settles for POS_NONE, are POS_APP and the application's own AppID 0x300 (the one applet
      // that runs); flips if the game is seen to read them, or a page gives them.
      if (cmd[1] != 0xFF)
        hle_stop("APT:A GetAppletManInfo AppletPos 0x%08x", unsigned(cmd[1]));
      cmd[0] = ipc_header(5, 5, 0);
      cmd[1] = 0;               // result
      cmd[2] = 0;               // AppletPos: POS_APP
      cmd[3] = 0x300;           // requested AppID
      cmd[4] = kHomeMenu;       // Home Menu AppID
      cmd[5] = 0x300;           // current AppID: Application
      return;
    case 0x002B0000:  // PrepareToJumpToHomeMenu
                      // (3dbrew "APT:PrepareToJumpToHomeMenu")
                      // (https://www.3dbrew.org/wiki/APT:PrepareToJumpToHomeMenu)
      // No request words; the reply is the result. "Applets returning to home-menu first use
      // commands APT:PrepareToJumpToHomeMenu and APT:JumpToHomeMenu" (NS and APT Services).
      if (g_home_prepared)
        hle_stop("APT:A PrepareToJumpToHomeMenu a second time");
      g_home_prepared = true;
      cmd[0] = ipc_header(0x2B, 1, 0);
      cmd[1] = 0;               // result
      return;
    case 0x000C0104: {  // SendParameter (3dbrew "APT:SendParameter")
                        // (https://www.3dbrew.org/wiki/APT:SendParameter)
      // Words 1-4 are source AppID, destination AppID, command and parameter size ("max is
      // 0x1000"); 5 is the descriptor 0x0 and 6 a handle; 7 is (size << 14) | 2 and 8 the
      // parameter. "This sets the parameter data state" for the destination. The port accepts
      // source 0x300, destination Home Menu 0x101, command 0x10,
      // COMMAND_REQUEST_FOR_SYS_APPLET, size up to 0x1000 and no handle (NS and APT Services,
      // AppIDs and Command); other values stop. No Home Menu runs here: the parameter is for it
      // alone and nothing reads it. ASSUMPTION: a parameter for the Home Menu never comes back
      // to the application; flips if the application is seen to receive it.
      if (g_resume == nullptr) hle_stop("APT:A SendParameter before Initialize");
      const uint32_t size = cmd[4];
      if (cmd[1] != 0x300 || cmd[2] != kHomeMenu || cmd[3] != 0x10 || size > 0x1000 ||
          cmd[5] != 0 || cmd[6] != 0 || cmd[7] != ((size << 14) | 2))
        hle_stop("APT:A SendParameter from 0x%x to 0x%x command 0x%x size 0x%x handle 0x%08x",
                 unsigned(cmd[1]), unsigned(cmd[2]), unsigned(cmd[3]), unsigned(size),
                 unsigned(cmd[6]));
      if (!guest_range_ok(cmd[8], size))
        hle_stop("APT:A SendParameter parameter at 0x%08x: not guest memory", unsigned(cmd[8]));
      // The application's next parameter is the Home Menu's answer: sender 0x101 and command
      // 3, COMMAND_RESPONSE. A parameter comes with the resume event: ReceiveParameter "is
      // called when the second APT:Initialize event is triggered" (its page). The Home Menu is
      // played here, at once. ASSUMPTION: the Home Menu answers COMMAND_REQUEST_FOR_SYS_APPLET
      // with COMMAND_RESPONSE, no data and no handle, before anything else; flips if a Home
      // Menu is seen to answer otherwise or the game to read data from it.
      if (g_parameter)
        hle_stop("APT:A SendParameter while the application's parameter is not received");
      g_parameter = true;
      g_parameter_command = 3;  // COMMAND_RESPONSE
      threads_signal(g_resume);
      cmd[0] = ipc_header(0xC, 1, 0);
      cmd[1] = 0;               // result
      return;
    }
    case 0x002C0044:  // JumpToHomeMenu (3dbrew "APT:JumpToHomeMenu")
                      // (https://www.3dbrew.org/wiki/APT:JumpToHomeMenu)
      // Words 1-5 are parameter size, descriptor 0x0, handle, (size << 14) | 2 and parameters;
      // the reply is the result. "Applets returning to home-menu first use commands
      // APT:PrepareToJumpToHomeMenu and APT:JumpToHomeMenu" (NS and APT Services). The port
      // accepts the empty request (size 0, descriptor 2, no handle) after
      // PrepareToJumpToHomeMenu. The Home Menu shows and returns at once here: its answer is the
      // parameter the application waits for, with the resume event, as SendParameter's answer
      // is. ASSUMPTION: a Home Menu that the user leaves at once wakes the application with
      // COMMAND_WAKEUP_BY_PAUSE (11), sender 0x101, no data and no handle; flips if a Home Menu
      // is seen to wake an application from HOME with another command (NS and APT Services
      // also lists 10, WAKEUP_BY_EXIT, and others).
      if (g_resume == nullptr) hle_stop("APT:A JumpToHomeMenu before Initialize");
      if (!g_home_prepared) hle_stop("APT:A JumpToHomeMenu without PrepareToJumpToHomeMenu");
      if (cmd[1] != 0 || cmd[2] != 0 || cmd[3] != 0 || cmd[4] != 2)
        hle_stop("APT:A JumpToHomeMenu size 0x%x handle 0x%08x descriptor 0x%08x",
                 unsigned(cmd[1]), unsigned(cmd[3]), unsigned(cmd[4]));
      if (g_parameter)
        hle_stop("APT:A JumpToHomeMenu while the application's parameter is not received");
      g_home_prepared = false;
      g_parameter = true;
      g_parameter_command = 11;   // COMMAND_WAKEUP_BY_PAUSE
      fprintf(stderr, "guest: APT JumpToHomeMenu: the Home Menu wakes the application at once "
                      "(WAKEUP_BY_PAUSE)\n");
      threads_signal(g_resume);
      cmd[0] = ipc_header(0x2C, 1, 0);
      cmd[1] = 0;               // result
      return;
    case 0x00400042:  // SendCaptureBufferInfo (3dbrew "APT:SendCaptureBufferInfo")
                      // (https://www.3dbrew.org/wiki/APT:SendCaptureBufferInfo)
      // Word 1 is the size, 2 (size << 14) | 2, 3 the CaptureBufferInfo. "The input size is
      // clamped to 0x20-bytes by NS. The input buffer with the clamped size is then copied to
      // a NS state buffer." This port takes the clamped 0x20-byte size and stops on other
      // sizes. ASSUMPTION: only ReceiveCaptureBufferInfo reads the state buffer back and only
      // the Home Menu would send it, which is absent here, so nothing is kept; flips if an
      // application command is seen to read it or a saved page names another reader.
      if (cmd[1] != 0x20 || cmd[2] != ((0x20u << 14) | 2))
        hle_stop("APT:A SendCaptureBufferInfo size 0x%x descriptor 0x%08x", unsigned(cmd[1]),
                 unsigned(cmd[2]));
      if (!guest_range_ok(cmd[3], 0x20))
        hle_stop("APT:A SendCaptureBufferInfo buffer at 0x%08x: not guest memory",
                 unsigned(cmd[3]));
      cmd[0] = ipc_header(0x40, 1, 0);
      cmd[1] = 0;               // result
      return;
    case 0x00430040:  // NotifyToWait (3dbrew "APT:NotifyToWait")
      // Word 1 is an AppID. The page calls this a stub in NS that does nothing and always
      // returns 0.
      cmd[0] = ipc_header(0x43, 1, 0);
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
      // port never sends). ReceiveParameter on command 11 (the Home Menu's wake-up) ends the
      // way to the Home Menu or back.
      if (!glance) g_parameter = false;
      if (!glance && g_parameter_command == 11) g_home_away = false;   // back from the Home Menu
      cmd[0] = glance ? 0x000E0104 : 0x000D0104;
      cmd[1] = 0;               // result
      cmd[2] = 0x101;           // sender: Home Menu (NS and APT Services, AppIDs)
      cmd[3] = g_parameter_command;   // NS and APT Services, Command
      cmd[4] = 0;               // actual parameter size: no data, nothing copied
      cmd[5] = glance ? 0 : 0x10;   // 0x0 (Glance), move handle descriptor (Receive)
      cmd[6] = 0;               // no handle
      cmd[7] = (0 << 14) | 2;   // static buffer descriptor of 0 bytes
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
