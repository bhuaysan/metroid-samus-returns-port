// Guest threads, the virtual clock and the guest lock.
#ifndef RUNTIME_HLE_THREADS_H
#define RUNTIME_HLE_THREADS_H

#include "handles.h"

// Event reset types (3dbrew "SVC", https://www.3dbrew.org/wiki/SVC, enum ResetType). Stored in
// KObject::a of an event; KObject::b of an event is 1 while it is signalled.
constexpr uint32_t kResetOneshot = 0;
constexpr uint32_t kResetSticky = 1;

KObject* thread_current();   // the object of the thread that holds the guest lock
uint32_t thread_current_slot();   // its slot: 0 for the main thread
// The same slot read without a dereference of a missing owner, for a signal handler: -1 before
// threads_init() has made the main thread's object.
int thread_current_slot_or_none();
void threads_init();         // the main thread's object; called from hle_init()
// True for a thread made by CreateThread that has not exited yet (never for the main thread).
bool thread_created_and_running(const KObject* thread);

// Called by svc_dispatch() before every handler: the virtual clock moves on by one call's step,
// and the sleepers and timed waiters whose wake time it reaches become ready. Every call, not
// only GetSystemTick, so that a thread that yields or polls in a loop while another sleeps
// lets the sleeper's time come.
void threads_clock_step();

// svc 0x28 GetSystemTick's count: the virtual clock, after this call's own step.
uint64_t threads_system_tick();

// Called by svc_dispatch() after every handler: if a thread of higher priority than the
// caller has become ready, the caller hands it the guest lock and waits for its turn.
void threads_preempt();

// The calling thread sleeps ns of the virtual clock, or yields at ns <= 0, as SleepThread does;
// the caller sets the registers it returns with before.
void threads_sleep(int64_t ns);

// Block the calling thread until one of objects[0..count) is signalled, and answer
// WaitSynchronizationN in its GuestCpu: r0 kResultSuccess and r1 the object's index, or r0
// kResultWaitTimeout (r1 left as the caller passed it). An object that is already signalled
// answers at once. timeout_ns < 0: no timeout; otherwise the wait ends with the timeout when the
// virtual clock reaches now + timeout_ns (0: at once, when nothing is signalled).
// When the thread blocks, the answer is written by whoever ends the wait (the waker or the
// timeout), together with the release of the references the wait holds; the blocked thread
// itself has nothing left to do but return (its continuation is data: GuestThread in
// threads.cpp). Kinds: event, thread, semaphore, mutex. For a semaphore KObject::b is its count
// and a wait that returns for it consumes one. For a mutex KObject::b is how many times its
// owner has locked it (0 while it is free), KObject::p is the owner's thread object, and a wait
// that returns for it locks it once more for the waiter. count is 1 to kMaxWaitObjects; the
// list is copied, the caller's array may go.
// ASSUMPTION: a mutex is recursive for its owner and KObject::b counts the locks; no saved page
// says so; flips if a saved page says the wait blocks or fails instead.
constexpr uint32_t kMaxWaitObjects = 64;   // our limit, not the kernel's: svc_sync.cpp stops above it
// 3dbrew "SVC" (https://www.3dbrew.org/wiki/SVC), kernel error-codes: "Timeout occurred with
// svcWaitSynchronization*, when timeout is not ~0".
constexpr uint32_t kResultWaitTimeout = 0x09401BFE;
void threads_wait_any(KObject* const* objects, uint32_t count, int64_t timeout_ns);

// Unlock a mutex the calling thread holds once; the last unlock frees it and hands it to the
// highest-priority thread that waits for it. False, and nothing changes, if the caller does
// not hold it.
// ASSUMPTION: each call removes one lock the caller holds, and the last release wakes its
// waiters; no saved page says so; flips if a saved page says it releases all locks or wakes
// differently.
bool threads_release_mutex(KObject* mutex);

// Mark an event signalled and wake the threads that wait for it (a ONESHOT event wakes
// exactly one, the highest-priority waiter, and is reset by that).
void threads_signal(KObject* event);

// Block the calling thread on an address of an address arbiter until
// threads_arbitrate_signal() names the same arbiter and address (svc_handles.cpp). That call
// writes ArbitrateAddress's answer (r0 kResultSuccess) into the woken thread's GuestCpu.
void threads_arbitrate_wait(KObject* arbiter, uint32_t address);

// Wake up to count of the threads that wait on that arbiter and address, the highest priority
// first; a negative count wakes all of them.
void threads_arbitrate_signal(KObject* arbiter, uint32_t address, int32_t count);

// The poll yield of a patched spin loop (svc.cpp's kSvcPollYield, threads.cpp): the caller gives
// the lock to the best ready thread, or with none the clock moves on to the next idle event; it
// is ready again after that event.
void threads_poll_yield();

#endif  // RUNTIME_HLE_THREADS_H
