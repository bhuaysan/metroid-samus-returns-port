// svc 0x13 CreateMutex, 0x14 ReleaseMutex, 0x17 CreateEvent, 0x18 SignalEvent, 0x19
// ClearEvent, 0x24 WaitSynchronization1 and 0x25 WaitSynchronizationN. Signatures: 3dbrew
// "SVC" (https://www.3dbrew.org/wiki/SVC); what waiting on each object kind means: 3dbrew
// "Multi-threading" (https://www.3dbrew.org/wiki/Multi-threading), Synchronization.
#include <string.h>

#include "handles.h"
#include "svc_handlers.h"
#include "threads.h"

namespace {
constexpr uint32_t kMaxWait = kMaxWaitObjects;   // threads.h: our limit, not the kernel's; more stops
}

// svc 0x13 CreateMutex. In: r1 initially locked flag. Out: r0 result, r1 mutex handle.
// The 3dbrew "SVC" page lists CreateMutex(Handle* mutex, bool initialLocked), but the saved
// Kernel ABI page has no 0x13 register row. The game's only site saves r0, passes a stack output
// word in r0 and 0 in r1, issues svc 0x13, and stores the returned r1 into the saved r0
// (docs/titles/msr.md, section 11). So r0 is the result, not a handle to write through, r1 is
// initially locked in and the mutex handle out, and no guest memory is written.
// Only an initially unlocked mutex is implemented: no saved page gives the semantics of an
// initially locked one, and the game's only site sends 0, so any other value stops by name.
void svc_create_mutex(GuestCpu* cpu) {
  const uint32_t initial_locked = cpu->r[1];
  if (initial_locked != 0)
    hle_stop("CreateMutex initially locked 0x%08x", unsigned(initial_locked));
  KObject* m = object_new(ObjKind::mutex);
  m->b = 0;           // lock count: unlocked
  m->p = nullptr;     // no owner
  cpu->r[1] = handle_open(m);
  cpu->r[0] = kResultSuccess;
}

// svc 0x14 ReleaseMutex. In: r0 mutex handle. Out: r0 result. Signature: Result ReleaseMutex(Handle
// mutex) (3dbrew "SVC"). What the kernel answers when the caller does not hold the mutex is not
// on a saved page: that stops.
// ASSUMPTION: each call removes one lock the caller holds, and the last one frees the mutex and
// wakes a waiter; no saved page gives the lock count or the wake on release; flips if a saved
// page says ReleaseMutex releases all locks or wakes differently.
void svc_release_mutex(GuestCpu* cpu) {
  KObject* m = handle_get(cpu->r[0], ObjKind::mutex);
  if (m == nullptr) {
    cpu->r[0] = kResultInvalidHandle;
    return;
  }
  if (!threads_release_mutex(m)) hle_stop("ReleaseMutex on a mutex this thread does not hold");
  cpu->r[0] = kResultSuccess;
}

// svc 0x17 CreateEvent. In: r1 reset type. Out: r0 result, r1 event handle.
// ONESHOT (0) and STICKY (1) only. PULSE (2) stops: 3dbrew "SVC", enum ResetType, says "It's
// unknown whether PULSE is a valid reset type for events".
void svc_create_event(GuestCpu* cpu) {
  const uint32_t type = cpu->r[1];
  if (type != kResetOneshot && type != kResetSticky) hle_stop("CreateEvent reset type %u", unsigned(type));
  KObject* e = object_new(ObjKind::event);
  e->a = type;
  e->b = 0;
  cpu->r[1] = handle_open(e);
  cpu->r[0] = kResultSuccess;
}

// svc 0x18 SignalEvent. In: r0 event handle. Out: r0 result.
void svc_signal_event(GuestCpu* cpu) {
  KObject* e = handle_get(cpu->r[0], ObjKind::event);
  if (e == nullptr) {
    cpu->r[0] = kResultInvalidHandle;
    return;
  }
  threads_signal(e);
  cpu->r[0] = kResultSuccess;
}

// svc 0x19 ClearEvent. In: r0 event handle. Out: r0 result. Resets the event, so a wait on it
// blocks until it is signalled again: 3dbrew "SVC", enum ResetType, says STICKY events wake up
// threads until they are explicitly reset by some thread.
void svc_clear_event(GuestCpu* cpu) {
  KObject* e = handle_get(cpu->r[0], ObjKind::event);
  if (e == nullptr) {
    cpu->r[0] = kResultInvalidHandle;
    return;
  }
  e->b = 0;
  cpu->r[0] = kResultSuccess;
}

// svc 0x24 WaitSynchronization1. In: r0 handle, r2-r3 s64 timeout nanoseconds. Out: r0 result.
// The registers are the 3dbrew "Kernel ABI" row 0x24 (https://www.3dbrew.org/wiki/Kernel_ABI);
// the game's wrapper and caller are in docs/titles/msr.md section 10. The waitable kinds and
// timeout semantics are WaitSynchronizationN's, below: events, threads, semaphores and mutexes,
// the current-thread alias, -1 waits for ever, 0 and above time out on the virtual clock with
// 0x09401BFE, below -1 stops, and the current-process alias or another object kind stops.
void svc_wait_synchronization1(GuestCpu* cpu) {
  const int64_t timeout = int64_t((uint64_t(cpu->r[3]) << 32) | cpu->r[2]);
  if (timeout < -1) hle_stop("WaitSynchronization1 with a timeout of %lld ns", (long long)timeout);
  const uint32_t handle = cpu->r[0];
  if (handle == kHandleCurrentProcess)
    hle_stop("WaitSynchronization1 on the current process");
  KObject* object = handle == kHandleCurrentThread ? thread_current() : handle_get_any(handle);
  if (object == nullptr) {
    cpu->r[0] = kResultInvalidHandle;
    return;
  }
  if (object->kind != ObjKind::event && object->kind != ObjKind::thread &&
      object->kind != ObjKind::semaphore && object->kind != ObjKind::mutex)
    hle_stop("WaitSynchronization1 on a %s", object_kind_name(object->kind));
  // threads_wait_any writes WaitSynchronizationN's r1 handle index; WaitSynchronization1's
  // Kernel ABI row has no r1 output and the game site reads only r0, so keep the caller's r1.
  const uint32_t caller_r1 = cpu->r[1];
  threads_wait_any(&object, 1, timeout);
  cpu->r[1] = caller_r1;
}

// svc 0x25 WaitSynchronizationN. In: r0 timeout ns low, r1 pointer to the handles, r2 count,
// r3 wait-all flag, r4 timeout ns high. Out: r0 result, r1 index of the handle that woke it.
// Only "any of them" is implemented; wait-all stops.
// Waitable: events, threads, semaphores and mutexes (3dbrew "Multi-threading", Synchronization).
// ASSUMPTION: a mutex is recursive for its owner, so a thread that waits on a mutex it already
// holds locks it once more; no saved page says so; flips if a saved page says the wait blocks or
// fails instead.
// The timeout: -1 waits for ever; 0 and above end the wait when the virtual clock reaches now +
// timeout (threads.cpp), 0 at once when nothing is signalled; either answers 0x09401BFE,
// "Timeout occurred with svcWaitSynchronization*, when timeout is not ~0" (3dbrew "SVC",
// Kernel error-codes; threads.h). Any other negative timeout stops: no page gives its meaning.
// ASSUMPTION: a timed-out wait leaves r1 as the caller passed it (no page gives r1 then; flips
// if a page gives r1 on a timeout or a game site reads the index after one).
void svc_wait_synchronization_n(GuestCpu* cpu) {
  const int64_t timeout = int64_t((uint64_t(cpu->r[4]) << 32) | cpu->r[0]);
  const uint32_t list = cpu->r[1], count = cpu->r[2], wait_all = cpu->r[3];
  if (timeout < -1) hle_stop("WaitSynchronizationN with a timeout of %lld ns", (long long)timeout);
  if (wait_all != 0) hle_stop("WaitSynchronizationN for all of %u handles", unsigned(count));
  if (count == 0 || count > kMaxWait) hle_stop("WaitSynchronizationN on %u handles", unsigned(count));
  // 3dbrew "SVC" lists 0xE0E01BF5 "an invalid address was used", but no saved page says
  // WaitSynchronizationN returns it for its handle list: stop, do not guess.
  if (!guest_range_ok(list, count * 4))
    hle_stop("WaitSynchronizationN handle list 0x%08x (%u handles) outside guest memory", unsigned(list),
             unsigned(count));
  KObject* objects[kMaxWait];
  for (uint32_t i = 0; i < count; ++i) {
    uint32_t handle;
    memcpy(&handle, reinterpret_cast<const void*>(list + i * 4), 4);   // may be unaligned
    // 0xFFFF8000 names the calling thread (3dbrew "SVC", special-purpose handles; "Multi-threading"
    // calls it "a handle alias for the currently active thread"). 0xFFFF8001 names the active
    // process (3dbrew "SVC", special-purpose handles), which is waitable as KProcess (3dbrew
    // "Multi-threading", Synchronization). Process waits are not implemented: stop by name, not
    // with an invalid-handle error.
    if (handle == kHandleCurrentProcess)
      hle_stop("WaitSynchronizationN on the current process");
    objects[i] = handle == kHandleCurrentThread ? thread_current() : handle_get_any(handle);
    if (objects[i] == nullptr) {
      cpu->r[0] = kResultInvalidHandle;
      return;
    }
    if (objects[i]->kind != ObjKind::event && objects[i]->kind != ObjKind::thread &&
        objects[i]->kind != ObjKind::semaphore && objects[i]->kind != ObjKind::mutex)
      hle_stop("WaitSynchronizationN on a %s", object_kind_name(objects[i]->kind));
  }
  // Writes r0 and r1 itself: at once, or, when the thread blocks, by the waker (threads.h).
  // Nothing may follow: a blocked thread's continuation is only the return to the game.
  threads_wait_any(objects, count, timeout);
}
