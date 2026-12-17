#include <string.h>

#include "handles.h"
#include "svc_handlers.h"
#include "threads.h"

// svc 0x21 CreateAddressArbiter. In: nothing. Out: r0 result, r1 handle.
void svc_create_address_arbiter(GuestCpu* cpu) {
  cpu->r[1] = handle_open(object_new(ObjKind::arbiter));
  cpu->r[0] = kResultSuccess;
}

// svc 0x22 ArbitrateAddress. In: r0 arbiter handle, r1 address, r2 type, r3 value (signed
// 32-bit), r4/r5 timeout. Out: r0 result. 3dbrew "Multi-threading"
// (https://www.3dbrew.org/wiki/Multi-threading), ArbitrateAddress: SIGNAL (0) "will resume up to
// value of the threads waiting on addr using an arbiter, starting with the highest-priority
// threads. If value is negative, all of these threads are released"; WAIT_IF_LESS_THAN (1) puts
// the thread "to sleep if that word is smaller than value" until a SIGNAL of the address;
// DECREMENT_AND_WAIT_IF_LESS_THAN (2) "will furthermore decrement the memory value before the
// comparison". The types with a timeout (3, 4) stop.
// ASSUMPTION: waiters belong to the arbiter and are keyed by (arbiter, address); no saved page
// says two arbiters share waiters at one address; flips if a saved page gives a different scope.
// ASSUMPTION: a wait that does not sleep answers 0 like one that slept; no saved page gives the
// result of the non-sleeping path; flips if a saved page gives another result.
// ASSUMPTION: the memory word is compared as signed 32-bit; no saved page spells out the
// signedness; flips if a saved page says it is unsigned.
void svc_arbitrate_address(GuestCpu* cpu) {
  KObject* arbiter = handle_get(cpu->r[0], ObjKind::arbiter);
  if (arbiter == nullptr) {
    cpu->r[0] = kResultInvalidHandle;
    return;
  }
  const uint32_t address = cpu->r[1], type = cpu->r[2];
  const int32_t value = int32_t(cpu->r[3]);
  if (type > 2) hle_stop("ArbitrateAddress type %u", unsigned(type));
  // What the kernel returns for an address outside the process is not on a saved page.
  if (!guest_range_ok(address, 4)) hle_stop("ArbitrateAddress address 0x%08x", unsigned(address));
  if (type == 0) {
    threads_arbitrate_signal(arbiter, address, value);
  } else {
    uint32_t word;
    memcpy(&word, reinterpret_cast<const void*>(address), 4);   // may be unaligned
    if (type == 2) {
      // Type 2 writes the word back: on a read-only address that would fault.
      if (!guest_range_writable(address, 4))
        hle_stop("ArbitrateAddress address 0x%08x: read-only memory", unsigned(address));
      --word;
      memcpy(reinterpret_cast<void*>(address), &word, 4);
    }
    if (int32_t(word) < value) {
      // r0 is written by the SIGNAL that wakes it (threads_arbitrate_signal): nothing may follow.
      threads_arbitrate_wait(arbiter, address);
      return;
    }
  }
  cpu->r[0] = kResultSuccess;
}

// svc 0x23 CloseHandle. In: r0 handle. Out: r0 result.
// "Using CloseHandle() with a KThread handle will terminate the specified thread only if the
// reference count reaches 0" (3dbrew "Multi-threading",
// https://www.3dbrew.org/wiki/Multi-threading, Threads). Ending a thread from outside is not
// implemented, so closing the last handle of a CreateThread thread that has not exited stops.
// The main thread is exempt: no handle to it is created here, only duplicates of 0xFFFF8000,
// and closing those must not end it.
// ASSUMPTION: closing the last handle to the main thread does not end it (no saved page says
// what else holds it); flips if a saved page or a game run shows the main thread ends when its
// last duplicate is closed.
void svc_close_handle(GuestCpu* cpu) {
  KObject* object = handle_get_any(cpu->r[0]);
  if (object != nullptr && object->kind == ObjKind::thread && thread_created_and_running(object) &&
      handle_count(object) == 1)
    hle_stop("CloseHandle of the last handle of a thread that has not exited");
  cpu->r[0] = handle_close(cpu->r[0]) ? kResultSuccess : kResultInvalidHandle;
}

// svc 0x27 DuplicateHandle. In: r1 original. Out: r0 result, r1 new handle.
void svc_duplicate_handle(GuestCpu* cpu) {
  const uint32_t original = cpu->r[1];
  KObject* object = nullptr;
  if (original == kHandleCurrentThread) {
    object = thread_current();
  } else if (original == kHandleCurrentProcess) {
    hle_stop("DuplicateHandle of the current process");   // never seen; do not guess
  } else {
    object = handle_get_any(original);
  }
  if (object == nullptr) {
    cpu->r[0] = kResultInvalidHandle;
    return;
  }
  cpu->r[1] = handle_open(object);
  cpu->r[0] = kResultSuccess;
}
