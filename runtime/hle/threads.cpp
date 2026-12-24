// Guest threads and the guest lock.
//
// Each guest thread is one host thread with its own GuestCpu (g_cpu is thread-local), its own
// thread-local block and its own signal stack. Exactly one guest thread runs at a time: the
// one g_owner names. Ownership changes hands only inside a service call - when the owner
// blocks, sleeps or exits, or when it made a higher-priority thread ready - and it is handed
// directly to the chosen thread, never left for the host scheduler to decide.
// Choice: the lowest priority number among the ready threads; within one priority, the one
// that became ready first (3dbrew "Multi-threading",
// https://www.3dbrew.org/wiki/Multi-threading: the scheduler always runs the highest-priority
// runnable thread and never time-slices).
//
// A thread that gives the lock away inside a service call leaves its continuation as data, never
// on its host stack: its GuestCpu (GuestThread::cpu) holds the registers the game gets back, and
// whoever ends the block - the waker, the timeout, the arbiter's SIGNAL - writes the call's result
// registers there and drops the references the block held. Once the thread has its turn again,
// all that is left on its host stack is the return through svc_common's restore tail
// (runtime/guest/entry.s): svc_dispatch's threads_preempt() then finds no ready thread that
// outranks it, since hand_over() chose it as the best, and nothing else runs between.
#include "threads.h"

#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ipc.h"
#include "state.h"
#include "svc_handlers.h"

namespace {

// kMaxThreads (guest.h): one thread-local block per slot; g_audio_woken and g_vblank_woken have
// one bit per slot.
static_assert(kMaxThreads <= 32,
              "the thread slots fit the scheduler's arrays, g_audio_woken and g_vblank_woken");
// 3dbrew "Multi-threading": "The priority of the app's main thread seems to be 0x30."
constexpr uint32_t kMainPriority = 0x30;
constexpr uint32_t kSignalStack = 64 * 1024;   // as trap.cpp's for the main thread
// CreateThread with a priority above 0x3F (3dbrew "Multi-threading",
// https://www.3dbrew.org/wiki/Multi-threading, CreateThread: "The thread priority value must be
// in the range 0x0..0x3F. Otherwise, error 0xE0E01BFD is returned.").
constexpr uint32_t kResultBadPriority = 0xE0E01BFD;

// The open continuation of a thread that does not hold the lock (GuestThread::cont).
enum class Cont : uint8_t {
  running,     // holds the lock, or is between svc_common and its handler
  start,       // made by CreateThread, never run: it starts at entry (guest_enter)
  wait,        // in WaitSynchronizationN: the waker or the timeout writes r0 (and r1)
  arbiter,     // in ArbitrateAddress: the SIGNAL writes r0
  sleep,       // in SleepThread with time left: no result registers
  preempted,   // ready, gave the lock to a better thread (or yielded): its results are in place
  poll,        // in a poll yield (threads_poll_yield): parked until the next idle event
};

struct GuestThread {
  KObject* object;
  GuestCpu* cpu;         // its host thread's g_cpu: where its registers wait while it is blocked
  Cont cont;             // what is left of its service call while another thread has the lock
  uint32_t slot;         // index of its thread-local block, and into g_threads
  uint32_t priority;     // lower number = higher priority
  int32_t processor;     // CreateThread's processor id (-2, 0 or 1); 0 for the main thread
  uint64_t seq;          // when it last became ready or began to wait: first come, first served
  bool ready;            // wants the lock and is not blocked
  bool sleeping;         // in SleepThread: wakes when the clock reaches wake_at
  bool timed;            // in a wait with a timeout: it times out when the clock reaches wake_at
  bool polling;          // in a poll yield: not ready until the next idle event (ready_pollers)
  uint64_t wake_at;      // while sleeping or timed: the tick count at which it wakes
  KObject* wait[kMaxWaitObjects];   // while blocked in threads_wait_any: its own copy of the list,
  uint32_t wait_count;              //   one reference each; wait_count is 0 while not waiting
  KObject* arbiter;      // non-null while blocked in threads_arbitrate_wait
  uint32_t address;      // the address it waits on there
  uint32_t mutexes;      // how many mutexes it holds
  uint32_t entry, stack_top, arg;
  pthread_t host;        // not for the main thread (slot 0), which is not ours to join
  pthread_cond_t turn;   // signalled when it becomes g_owner; only this thread waits on it
  void* sigstack;        // its signal stack (malloc); freed only after the host thread is joined
};

// Host threads that have run ExitThread but may still be on their way out of pthread_exit,
// and so may still have their signal stack installed. The next CreateThread joins them and
// frees the stacks. At most every slot but the main thread's is here.
struct Exited {
  pthread_t host;
  void* sigstack;
};
Exited g_exited[kMaxThreads];
uint32_t g_exited_count = 0;

pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;   // protects everything below
// Each thread waits for its turn on its own GuestThread::turn, and a hand-over signals only the
// new owner's: no thread wakes only to find it is not the owner and sleep again. Who becomes
// g_owner does not depend on how the wake-up is delivered.
GuestThread* g_threads[kMaxThreads];
GuestThread* g_owner = nullptr;
uint64_t g_seq = 0;
// True while the scheduler picks the next owner itself (during wake_sleepers or an audio
// frame's wake-up): make_ready() leaves the choice to that pick instead of handing over inside
// the wake-up loop.
bool g_idle = false;
// One bit per slot of the threads the last audio frame woke, kept while only they have had the
// lock since (hand_over).
uint32_t g_audio_woken = 0;
// One bit per slot of the threads the last VBlank pair woke, kept while only they have had the
// lock since (hand_over).
uint32_t g_vblank_woken = 0;
// Whether a wake-up of a thread that is not g_owner was reported (once, wait_for_turn).
bool g_woke_other = false;
// The virtual clock that GetSystemTick reads: ARM11 ticks, 268,111,856 per second (3dbrew
// "Hardware", https://www.3dbrew.org/wiki/Hardware: ARM11 268 MHz and svcGetSystemTick's tick
// counter), counted from 0 at the start of the process. It moves with the guest's progress only,
// never with host time, so that runs are the same: each service call adds kTicksPerCall before
// its handler runs; when no thread is ready, it moves on to the earliest sleeper's or timed
// wait's wake time (hand_over).
constexpr uint64_t kTicksPerSecond = 268111856;
// ASSUMPTION: one service call advances the virtual clock by 268 ticks (about 1 us at the
// 268,111,856 Hz tick rate), a fixed step that makes runs deterministic and lets a sleeper wake
// while another thread yields or polls in a loop; flips if a saved page or the game shows a
// different cost per call.
constexpr uint64_t kTicksPerCall = 268;
uint64_t g_ticks = 0;

// A thread's ID is stored in KObject::a (GetThreadId, svc_reslimit.cpp): stable for the life of
// the object, unique among threads, and never 0.
uint32_t g_next_thread_id = 0;
uint32_t next_thread_id() {
  ++g_next_thread_id;
  if (g_next_thread_id == 0) g_next_thread_id = 1;
  return g_next_thread_id;
}

// ns (> 0) as ticks, rounded up: a sleep never ends before the time asked. In two parts, so
// that no product overflows.
uint64_t ticks_from_ns(uint64_t ns) {
  return ns / 1000000000 * kTicksPerSecond + (ns % 1000000000 * kTicksPerSecond + 999999999) / 1000000000;
}

// The DSP's audio frames on the virtual clock: frame k at ceil(k * 268,111,856 * 160 / 32,728)
// ticks, a grid from tick 0. The rate: 3dbrew "Hardware"
// (https://www.3dbrew.org/wiki/Hardware), the DSP "24ch 32728Hz sampling rates", the ARM11
// "268,111,856.0" Hz; 3dbrew "DSP Memory Region"
// (https://www.3dbrew.org/wiki/DSP_Memory_Region), "160 samples per audio frame". So a frame is
// 1,310,739.95 ticks, 204.55 a second. 160 / 32,728 = 20 / 4,091; in two parts like
// ticks_from_ns.
constexpr uint64_t kAudioNum = kTicksPerSecond * 20, kAudioDen = 4091;
uint64_t audio_at(uint64_t k) {
  return k / kAudioDen * kAudioNum + (k % kAudioDen * kAudioNum + kAudioDen - 1) / kAudioDen;
}
// The index of the first audio frame after now. The DSP's first frame is the first grid point
// after the start-up pipe write has started it, seen at an idle.
uint64_t next_audio(uint64_t now) {
  const uint64_t k = now / kAudioNum * kAudioDen + now % kAudioNum * kAudioDen / kAudioNum;
  return audio_at(k) > now ? k : k + 1;
}
// g_audio_k: the index of the next audio frame to raise, valid once g_audio_on; g_audio_frames:
// the audio frames raised so far.
bool g_audio_on = false;
uint64_t g_audio_k = 0;
uint32_t g_audio_frames = 0;

// When the next audio frame is due, or UINT64_MAX while the DSP has not started or sleeps: no
// audio frames from its sleep request until it is woken; the first after the wake-up is the
// first grid point after the clock then, as at start-up.
uint64_t audio_due() {
  if (g_audio_on && !dsp_started()) g_audio_on = false;
  if (!g_audio_on) {
    if (!dsp_started()) return UINT64_MAX;
    g_audio_on = true;
    g_audio_k = next_audio(g_ticks);
  }
  return audio_at(g_audio_k);
}

// The VBlank pair of both screens on the virtual clock: pair k at ceil(k * 268,111,856 / 60)
// ticks, a grid from tick 0. The tick rate is 268,111,856 Hz (3dbrew "Hardware",
// https://www.3dbrew.org/wiki/Hardware, ARM11). ASSUMPTION: the screens produce 60 VBlank pairs
// per second; no saved page gives the LCD refresh rate; flips if a saved page or the game shows
// another rate.
constexpr uint64_t kVblankDen = 60;
uint64_t vblank_at(uint64_t k) {
  return k / kVblankDen * kTicksPerSecond +
         (k % kVblankDen * kTicksPerSecond + kVblankDen - 1) / kVblankDen;
}
// The index of the first VBlank pair after now.
uint64_t next_vblank_index(uint64_t now) {
  const uint64_t k = now / kTicksPerSecond * kVblankDen +
                     now % kTicksPerSecond * kVblankDen / kTicksPerSecond;
  return vblank_at(k) > now ? k : k + 1;
}
// g_vblank_k: the index of the next VBlank pair to raise. g_frames: the VBlank pairs raised so
// far. g_frames_max: --frames' count (0 when not given). g_stop_at: --stop-at-frame's count
// (0 when not given). g_lever: --lever's mask (ipc.h kLever*), set by main() before the game
// starts and read only.
uint64_t g_vblank_k = 1;
uint32_t g_frames = 0;
uint32_t g_frames_max = 0;
uint32_t g_stop_at = 0;
uint32_t g_lever = 0;

// --frames and --stop-at-frame: a decimal whole number from 1 to 999999999.
constexpr const char* kCountWhy = "not a whole number from 1 to 999999999";
bool parse_count(const char* text, uint32_t* out) {
  if (text == nullptr || *text == '\0') return false;
  uint64_t n = 0;
  for (const char* p = text; *p != '\0'; ++p) {
    if (*p < '0' || *p > '9') return false;
    n = n * 10 + uint64_t(*p - '0');
    if (n > 999999999) return false;
  }
  if (n < 1) return false;
  *out = uint32_t(n);
  return true;
}

bool before(const GuestThread* a, const GuestThread* b) {
  return b == nullptr || a->priority < b->priority ||
         (a->priority == b->priority && a->seq < b->seq);
}

GuestThread* best_ready() {
  GuestThread* best = nullptr;
  for (GuestThread* t : g_threads)
    if (t != nullptr && t->ready && before(t, best)) best = t;
  return best;
}

void wake_waiters(KObject* o);
void make_ready(GuestThread* t);

// The end of a blocked WaitSynchronizationN, written by whoever ends it into the waiting thread's
// GuestCpu (threads.h): the result, the index on success, and the release of the wait's references.
// index < 0: the timeout, r1 stays as the caller passed it (svc_sync.cpp's ASSUMPTION).
void finish_wait(GuestThread* t, int32_t index) {
  if (index < 0) {
    t->cpu->r[0] = kResultWaitTimeout;
  } else {
    t->cpu->r[1] = uint32_t(index);
    t->cpu->r[0] = kResultSuccess;
  }
  const uint32_t count = t->wait_count;
  t->wait_count = 0;
  for (uint32_t i = 0; i < count; ++i) object_release(t->wait[i]);
}

// Every sleeper, and every timed waiter, whose wake time the clock has reached becomes ready:
// the earliest wake time first, and among equal ones the thread that began to sleep or wait
// first. A timed waiter leaves its wait with the timeout written (finish_wait).
void wake_sleepers() {
  for (;;) {
    GuestThread* due = nullptr;
    for (GuestThread* t : g_threads)
      if (t != nullptr && (t->sleeping || t->timed) && t->wake_at <= g_ticks &&
          (due == nullptr || t->wake_at < due->wake_at ||
           (t->wake_at == due->wake_at && t->seq < due->seq)))
        due = t;
    if (due == nullptr) return;
    if (due->timed) {
      due->timed = false;
      finish_wait(due, -1);
    }
    due->sleeping = false;
    make_ready(due);
  }
}

// The earliest timeout of a timed wait, or UINT64_MAX when no thread waits with one.
uint64_t first_timeout() {
  uint64_t at = UINT64_MAX;
  for (const GuestThread* t : g_threads)
    if (t != nullptr && t->timed && t->wake_at < at) at = t->wake_at;
  return at;
}

// Whether a thread is parked in a poll yield (threads_poll_yield).
bool any_polling() {
  for (const GuestThread* t : g_threads)
    if (t != nullptr && t->polling) return true;
  return false;
}

// After an idle event: the threads parked in a poll yield are ready again, after the threads
// the event woke (a later seq), so that among equal priorities a woken one runs first. A poller
// spins on the 3DS until an interrupt; here its yield waits for the next event, the time it
// would have spun.
void ready_pollers() {
  for (GuestThread* t : g_threads)
    if (t != nullptr && t->polling) {
      t->polling = false;
      t->ready = true;
      t->seq = ++g_seq;
    }
}

constexpr const char* kStuck = "no guest thread can run: every one is waiting or has ended";

// The end of a run with a frame count: --stop-at-frame stops before --frames' end at the same
// idle. Called at the entry of idle_vblank(), the first idle after the counted pair, with
// g_frames the VBlank pairs raised so far.
void end_if_done() {
  if (g_stop_at != 0 && g_frames == g_stop_at)
    hle_stop("forced at frame %u (test)", unsigned(g_frames));
  if (g_frames_max != 0 && g_frames == g_frames_max) {
    hid_input_report_unseen();
    fprintf(stderr, "dsp: %u audio frames\n", unsigned(g_audio_frames));
    fprintf(stderr, "guest: END after %u frames\n", unsigned(g_frames));
    capture_exit_code(4);
    exit(4);
  }
}

// No thread is ready, and the next audio frame is due before every other event: the clock moves
// on to it (an overdue one is raised at once), dsp_audio_frame() is called and the event the
// game registered for it is signalled. The threads it wakes are recorded in g_audio_woken while
// only they have had the lock since. It may wake none: hand_over() then looks again.
// alone: no thread sleeps and no timed wait is pending, so audio frames are all that is left to
// wake a thread: the run stops by name when this one wakes none, or when the last one ran only
// the threads it woke.
void idle_audio(uint64_t at, bool alone) {
  if (alone && g_audio_woken != 0 && !any_polling())
    hle_stop("no guest thread can run: every one is waiting, and the last audio frame ran only "
             "the threads it woke");
  if (at > g_ticks) g_ticks = at;
  ++g_audio_k;
  ++g_audio_frames;
  KObject* audio = dsp_audio_frame();
  if (audio != nullptr) {
    g_idle = true;
    audio->b = 1;
    wake_waiters(audio);
    g_idle = false;
  }
  for (GuestThread* t : g_threads) {   // none was ready before: every ready one was woken now
    if (t == nullptr || !t->ready) continue;
    g_audio_woken |= 1u << t->slot;
    if (g_vblank_woken != 0) g_vblank_woken |= 1u << t->slot;
  }
  if (alone && g_audio_woken == 0 && !any_polling()) hle_stop("%s", kStuck);
  ready_pollers();
  g_owner = best_ready();
}

// The rest of a VBlank idle after the pair was queued and the relay event's waiters woken. A
// sleeper or timed waiter whose wake time falls at this same grid point is not woken here: the
// VBlank's own waiters take the lock first, and hand_over_rest's wake branch wakes it once they
// next block. timeout suppresses the no-wake stop because that wake time will make a thread
// ready in the next step. Records nothing of the sleeper in g_vblank_woken (the VBlank did not
// wake it). The run stops by name when no thread became ready and none polls, then the pollers
// become ready again and the best ready thread takes the lock.
void idle_vblank_rest(bool alone, bool timeout) {
  if (alone && g_vblank_woken == 0 && !timeout && !any_polling()) hle_stop("%s", kStuck);
  ready_pollers();
  g_owner = best_ready();
}

// No thread is ready, and the next VBlank pair is due before every other event: the clock moves
// on to its grid point (an overdue pair is raised at once, without moving the clock back),
// gsp_vblank() queues PDC0/PDC1 and the relay event is signalled. The threads it wakes are
// recorded in g_vblank_woken while only they have had the lock since; the grid's next pair is
// the first grid point after the clock. It may wake none: hand_over() then looks again.
// alone: no thread sleeps and no timed wait is pending, so VBlanks are all that is left to wake a
// thread: the run stops by name when one wakes none, or when the last one ran only the threads
// it woke.
// timeout: a wake time or timeout falls at this same grid point (hand_over raises VBlank before
// a tie); idle_vblank_rest leaves the threads due then for hand_over_rest's wake branch, so the
// VBlank's own waiters run first and the no-wake stop is suppressed until the wake step.
// end_if_done() runs at the entry, after the stuck check and before gsp_vblank(): the first idle
// after the counted pair ends or stops the run, while that pair's own event, wake and rest finish
// normally, and audio frames due before this idle are raised first.
void idle_vblank(uint64_t at, bool alone, bool timeout) {
  if (alone && g_vblank_woken != 0 && !any_polling())
    hle_stop("no guest thread can run: every one is waiting, and the last VBlank ran only the "
             "threads it woke");
  end_if_done();
  bool pair = false;
  KObject* relay = gsp_vblank(&pair);
  if (relay == nullptr) hle_stop("%s", kStuck);   // nothing to raise, and nothing else to wake
  if (pair) {
    if (at > g_ticks) g_ticks = at;
    g_vblank_k = next_vblank_index(g_ticks);
  }
  if (relay != nullptr) {
    g_idle = true;
    relay->b = 1;
    wake_waiters(relay);
    if (pair) {
      ++g_frames;
      capture_frame(g_frames);   // --capture: the frame before it is complete
      // The save point: every guest thread is parked in a service call with its results written,
      // the clock is on the pair's grid point, and the frame's input is next.
      state_at_frame(g_frames, timeout);
      KObject* input[kHidFrameEvents];
      for (uint32_t i = 0, n = hid_input_frame(g_frames, g_ticks, input); i < n; ++i) {
        input[i]->b = 1;
        wake_waiters(input[i]);
      }
    }
    g_idle = false;
  }
  for (GuestThread* t : g_threads)   // none was ready before: every ready one was woken now
    if (t != nullptr && t->ready) g_vblank_woken |= 1u << t->slot;
  idle_vblank_rest(alone, timeout);
}

// While no VBlank can be raised, a clock jump from `from` passes the grid points up to the clock
// without a pair, and they are not owed later. A grid point the clock had passed already, by
// service-call steps while a VBlank could be raised, stays due: the next idle that can raise one
// raises it at once.
void skip_vblanks(uint64_t from) {
  if (vblank_at(g_vblank_k) > from && vblank_at(g_vblank_k) <= g_ticks)
    g_vblank_k = next_vblank_index(g_ticks);
}

// The event-selection loop of hand_over: while no thread is ready, the clock moves on to the
// earliest event in clock order: pending GX completions, the next VBlank pair or audio frame on
// its grid point, or the earliest wake time of a sleeper or of a timed wait: the clock jumps to
// it and the threads due then wake. What is due there is raised, and the loop looks again: a
// sleep across grid points raises each pair/frame on its own grid point, and a sleeper wakes at
// its own time, never earlier. With none sleeping and no timed wait, the started DSP's audio
// frames and VBlanks are the only events left; with no event due, a poller goes on (there is no
// service event that could wake it); otherwise the run stops by name because nothing can wake a
// thread. Grid points of a source that cannot be raised (no relay event, unmapped shared memory,
// skip-PDC flags, or a sleeping DSP) are skipped, not waited on (skip_vblanks).
// ASSUMPTION: at equal ticks a VBlank pair comes before a wake time or timeout and before an
// audio frame, and a wake time or timeout comes before an audio frame (the code's "audio < wake"
// is strict); no saved page orders them; flips if a trace of the game's sleeps and the DSP shows
// another order.
void hand_over_rest() {
  while (g_owner == nullptr) {
    uint64_t sleep = UINT64_MAX;
    for (const GuestThread* t : g_threads)
      if (t != nullptr && t->sleeping && t->wake_at < sleep) sleep = t->wake_at;
    const uint64_t audio = audio_due();
    const uint64_t timeout = first_timeout();
    const uint64_t wake = sleep < timeout ? sleep : timeout;
    const bool completions = gsp_completions_pending();
    const bool vblank_on = gsp_idle_possible();
    const uint64_t vblank = vblank_on ? vblank_at(g_vblank_k) : UINT64_MAX;
    if (wake == UINT64_MAX) {
      if (completions) {
        idle_vblank(g_ticks, true, false);
        continue;
      }
      if (vblank != UINT64_MAX && vblank <= g_ticks) {
        idle_vblank(vblank, true, false);
        continue;
      }
      if (vblank == UINT64_MAX && audio == UINT64_MAX) {
        if (any_polling()) {
          // No event can come: a poller just goes on (on the 3DS it would spin on), the clock
          // unmoved; what it polls for can only come from itself.
          ready_pollers();
          g_owner = best_ready();
          continue;
        }
        // idle_vblank stops by name: its last-VBlank check, then end_if_done (the first idle
        // after the counted pair ends or stops the run), then no relay event to signal.
        idle_vblank(g_ticks, true, false);
        continue;
      }
      if (vblank != UINT64_MAX && (audio == UINT64_MAX || vblank <= audio)) {
        idle_vblank(vblank, true, false);
      } else {
        // Only an audio frame with no VBlank possible is the audio-only case: with a VBlank
        // possible, a later pair can still wake a thread (idle_audio(.., false)).
        const uint64_t from = g_ticks;
        idle_audio(audio, !vblank_on);
        if (!vblank_on) skip_vblanks(from);
      }
      continue;
    }
    // A wake time is pending: it will wake a thread whatever an event does, so the stuck stops
    // of idle_vblank(.., false) and idle_audio(.., false) do not apply. Earliest event first;
    // at equal ticks VBlank/completions go before the wake and the wake before an audio frame.
    if (completions) {
      idle_vblank(g_ticks, false, wake <= g_ticks);
      continue;
    }
    if (vblank != UINT64_MAX && vblank <= wake && (audio == UINT64_MAX || vblank <= audio)) {
      const uint64_t now = vblank > g_ticks ? vblank : g_ticks;
      idle_vblank(vblank, false, wake <= now);
      continue;
    }
    if (audio != UINT64_MAX && audio < wake && (vblank == UINT64_MAX || audio < vblank)) {
      const uint64_t from = g_ticks;
      idle_audio(audio, false);
      if (!vblank_on) skip_vblanks(from);
      continue;
    }
    const uint64_t from = g_ticks;
    if (wake > g_ticks) g_ticks = wake;
    if (!vblank_on) skip_vblanks(from);
    g_idle = true;   // make_ready() leaves the choice to the line below
    wake_sleepers();
    g_idle = false;
    ready_pollers();
    g_owner = best_ready();
  }
}

// The owner gives the lock away: to the best ready thread, with hand_over_rest() moving the
// clock over idle events until one is ready. The threads the last event woke keep their set
// while they are the only ones that have had the lock since.
void hand_over() {
  g_owner = best_ready();
  hand_over_rest();
  if (g_owner != nullptr) {
    g_owner->ready = false;
    if ((g_audio_woken >> g_owner->slot & 1) == 0) g_audio_woken = 0;
    if ((g_vblank_woken >> g_owner->slot & 1) == 0) g_vblank_woken = 0;
  }
  // g_owner is not null here: the loop above ends only with an owner (or the run's end). Only
  // a thread that holds g_lock as the owner changes g_owner, and the new owner holds it until it
  // gives the lock away again, so the owner signalled here is still the owner when it wakes.
  pthread_cond_signal(&g_owner->turn);
}

void make_ready(GuestThread* t) {
  t->ready = true;
  t->seq = ++g_seq;
  if (g_owner == nullptr && !g_idle) hand_over();
}

void wait_for_turn(GuestThread* t) {
  while (g_owner != t) {
    pthread_cond_wait(&t->turn, &g_lock);
    // Only the new owner is signalled (hand_over), so this is a spurious wake-up (on bionic a
    // signal that interrupts the futex wait returns 0) or a hand-over that signalled the wrong
    // thread. Either way the loop waits again and the run is unchanged, so it is no failure: it
    // is noted once, without FAIL, and tests/guest/run.sh refuses any test log with this line,
    // which a wrong signal on every hand-over cannot avoid.
    if (g_owner != t && !g_woke_other) {
      g_woke_other = true;
      fprintf(stderr, "guest: hand-over: slot %u woke while slot %u owns the lock; it waits again\n",
              unsigned(t->slot), unsigned(g_owner->slot));
    }
  }
}

bool try_acquire(KObject* o, GuestThread* by) {   // a signalled object satisfies one waiter
  // A mutex is free while KObject::b is 0; a wait locks it for the waiter, which becomes its
  // owner (KObject::p, its thread object). 3dbrew "Multi-threading" (Synchronization): "KMutex:
  // Acquires a lock on the mutex (blocks until this succeeds)".
  // ASSUMPTION: a mutex is recursive for its owner and KObject::b counts the locks, so the
  // owner's own wait locks it once more and returns at once; no saved page says so; flips if a
  // saved page says the wait blocks or fails instead.
  if (o->kind == ObjKind::mutex) {
    if (o->b != 0 && o->p == by->object) {
      ++o->b;
      return true;
    }
    if (o->b != 0) return false;
    o->b = 1;
    o->p = by->object;
    ++by->mutexes;
    return true;
  }
  if (o->b == 0) return false;
  if (o->kind == ObjKind::event && o->a == kResetOneshot) o->b = 0;
  // A semaphore's count is KObject::b, and a wait consumes one of it (3dbrew "Multi-threading",
  // Synchronization: "KSemaphore: This consumes a value from the semaphore count, if possible,
  // otherwise continues to wait").
  if (o->kind == ObjKind::semaphore) --o->b;
  return true;
}

void wake_waiters(KObject* o) {
  for (;;) {
    GuestThread* best = nullptr;
    uint32_t index = 0;
    for (GuestThread* t : g_threads) {
      if (t == nullptr || t->wait_count == 0 || !before(t, best)) continue;
      for (uint32_t i = 0; i < t->wait_count; ++i) {
        if (t->wait[i] != o) continue;
        best = t;
        index = i;
        break;
      }
    }
    if (best == nullptr || !try_acquire(o, best)) return;
    best->timed = false;   // signalled before its timeout
    // The references go now, not when it runs: o itself stays alive here, by the reference of
    // whoever signals it (a handle, or a thread's own reference until it exits).
    finish_wait(best, int32_t(index));
    make_ready(best);
  }
}

void* thread_start(void* raw) {
  GuestThread* t = static_cast<GuestThread*>(raw);
  // sigaltstack is per thread; trap.cpp's handler runs SA_ONSTACK, never on the guest stack.
  stack_t ss{};
  ss.ss_sp = malloc(kSignalStack);
  ss.ss_size = kSignalStack;
  if (ss.ss_sp == nullptr || sigaltstack(&ss, nullptr) != 0) hle_stop("CreateThread: no signal stack");
  t->sigstack = ss.ss_sp;
  g_cpu.guest_tls = kTlsBase + t->slot * kTlsSize;
  pthread_mutex_lock(&g_lock);
  t->cpu = &g_cpu;   // under the lock: a waker reads it (it cannot block before it has run)
  wait_for_turn(t);
  t->cont = Cont::running;
  pthread_mutex_unlock(&g_lock);
  guest_enter(t->entry, t->stack_top, t->arg);
}

}  // namespace

bool threads_frames_set(const char* text, const char** why) {
  uint32_t n = 0;
  if (!parse_count(text, &n)) {
    *why = kCountWhy;
    return false;
  }
  g_frames_max = n;
  return true;
}

bool threads_stop_at_set(const char* text, const char** why) {
  uint32_t n = 0;
  if (!parse_count(text, &n)) {
    *why = kCountWhy;
    return false;
  }
  g_stop_at = n;
  return true;
}

bool lever_set(const char* text, const char** why) {
  uint32_t n = 0, digits = 0;
  for (; text[digits] >= '0' && text[digits] <= '9' && digits < 10; ++digits)
    n = n * 10 + uint32_t(text[digits] - '0');
  if (digits == 0 || digits > 9 || text[digits] != '\0') {
    *why = "not a whole number from 0 to 999999999";
    return false;
  }
  if ((n & ~kLeversKnown) != 0) {
    *why = "a bit no lever has";
    return false;
  }
  g_lever = n;
  return true;
}

uint32_t lever_mask() { return g_lever; }

KObject* thread_current() {
  return g_owner->object;
}

uint32_t thread_current_slot() {
  return g_owner->slot;
}

int thread_current_slot_or_none() {
  const GuestThread* owner = g_owner;
  return owner != nullptr ? int(owner->slot) : -1;
}

bool thread_created_and_running(const KObject* thread) {
  const GuestThread* t = static_cast<const GuestThread*>(thread->p);   // null once it exited
  return t != nullptr && t->slot != 0;
}

void threads_init() {
  GuestThread* t = new GuestThread{};
  pthread_cond_init(&t->turn, nullptr);
  t->object = object_new(ObjKind::thread);
  t->object->p = t;
  t->object->a = next_thread_id();
  t->priority = kMainPriority;
  t->cpu = &g_cpu;   // hle_init() runs on the main thread
  t->cont = Cont::running;
  // A running thread holds one reference to its own object, dropped by ExitThread: the
  // object lives while the thread runs or a handle to it is open.
  object_retain(t->object);
  g_threads[0] = t;
  g_owner = t;
}

void threads_clock_step() {
  pthread_mutex_lock(&g_lock);
  g_ticks += kTicksPerCall;
  // The caller keeps the lock: its handler runs next, and the woken threads are in the choice
  // of whatever gives the lock away (a yield, a wait, a sleep) or of threads_preempt() after it.
  wake_sleepers();
  pthread_mutex_unlock(&g_lock);
}

uint64_t threads_system_tick() {
  pthread_mutex_lock(&g_lock);
  const uint64_t now = g_ticks;
  pthread_mutex_unlock(&g_lock);
  return now;
}

void threads_preempt() {
  pthread_mutex_lock(&g_lock);
  GuestThread* me = g_owner;
  const GuestThread* best = best_ready();
  if (best != nullptr && best->priority < me->priority) {
    me->cont = Cont::preempted;
    make_ready(me);
    hand_over();
    wait_for_turn(me);
    me->cont = Cont::running;
  }
  pthread_mutex_unlock(&g_lock);
}

void threads_wait_any(KObject* const* objects, uint32_t count, int64_t timeout_ns) {
  pthread_mutex_lock(&g_lock);
  GuestThread* me = g_owner;
  for (uint32_t i = 0; i < count; ++i) {
    if (try_acquire(objects[i], me)) {
      me->cpu->r[1] = i;
      me->cpu->r[0] = kResultSuccess;
      pthread_mutex_unlock(&g_lock);
      return;
    }
  }
  if (timeout_ns == 0) {   // nothing signalled and no time to wait: the timeout at once
    me->cpu->r[0] = kResultWaitTimeout;
    pthread_mutex_unlock(&g_lock);
    return;
  }
  for (uint32_t i = 0; i < count; ++i) {   // alive until the wait ends (finish_wait)
    object_retain(objects[i]);
    me->wait[i] = objects[i];
  }
  me->wait_count = count;
  me->seq = ++g_seq;
  if (timeout_ns > 0) {   // on the virtual clock, from now (after this call's step), as a sleep
    me->timed = true;
    me->wake_at = g_ticks + ticks_from_ns(uint64_t(timeout_ns));
  }
  me->cont = Cont::wait;
  hand_over();
  wait_for_turn(me);   // the waker or the timeout has written r0, r1 and released the list
  me->cont = Cont::running;
  pthread_mutex_unlock(&g_lock);
}

// ASSUMPTION: each call releases one lock of the owner's, and only the last release frees the
// mutex and wakes its waiters; no saved page gives the lock count; flips if a saved page says
// ReleaseMutex releases all locks or wakes differently.
bool threads_release_mutex(KObject* mutex) {
  pthread_mutex_lock(&g_lock);
  GuestThread* me = g_owner;
  const bool held = mutex->b != 0 && mutex->p == me->object;
  if (held && --mutex->b == 0) {
    mutex->p = nullptr;
    --me->mutexes;
    wake_waiters(mutex);   // the best waiter locks it; threads_preempt() lets it run first
  }
  pthread_mutex_unlock(&g_lock);
  return held;
}

void threads_signal(KObject* event) {
  pthread_mutex_lock(&g_lock);
  event->b = 1;
  wake_waiters(event);
  pthread_mutex_unlock(&g_lock);
}

void threads_arbitrate_wait(KObject* arbiter, uint32_t address) {
  pthread_mutex_lock(&g_lock);
  GuestThread* me = g_owner;
  object_retain(arbiter);   // alive until the wait ends, as for threads_wait_any
  me->arbiter = arbiter;
  me->address = address;
  me->seq = ++g_seq;
  me->cont = Cont::arbiter;
  hand_over();
  wait_for_turn(me);   // the SIGNAL has written r0 and released the arbiter
  me->cont = Cont::running;
  pthread_mutex_unlock(&g_lock);
}

void threads_arbitrate_signal(KObject* arbiter, uint32_t address, int32_t count) {
  pthread_mutex_lock(&g_lock);
  for (int32_t woken = 0; count < 0 || woken < count; ++woken) {
    GuestThread* best = nullptr;
    for (GuestThread* t : g_threads)
      if (t != nullptr && t->arbiter == arbiter && t->address == address && before(t, best)) best = t;
    if (best == nullptr) break;
    best->arbiter = nullptr;
    best->cpu->r[0] = kResultSuccess;   // ArbitrateAddress's answer to the waiter
    object_release(arbiter);   // the waiter's; the caller's handle keeps the arbiter alive
    make_ready(best);   // threads_preempt() lets it run first if it outranks the caller
  }
  pthread_mutex_unlock(&g_lock);
}

// svc 0x08 CreateThread. In: r0 priority, r1 entry, r2 argument, r3 stack top, r4 processor
// id. Out: r0 result, r1 thread handle (3dbrew "Multi-threading",
// https://www.3dbrew.org/wiki/Multi-threading, CreateThread).
void svc_create_thread(GuestCpu* cpu) {
  const uint32_t priority = cpu->r[0], entry = cpu->r[1], arg = cpu->r[2];
  const uint32_t stack_top = cpu->r[3] & ~7u;   // the kernel clears the low three bits
  const int32_t processor = int32_t(cpu->r[4]);
  if (priority > 0x3F) {
    cpu->r[0] = kResultBadPriority;
    return;
  }
  if (priority < 0x18) hle_stop("CreateThread priority 0x%x (applications use 0x18-0x3F)", unsigned(priority));
  // 3dbrew "Multi-threading", CreateThread: processor 0 is the application core, 1 the system
  // core, -2 the process's default. Each one runs as an ordinary guest thread under the one
  // guest lock and the one priority rule, never alongside another. Any other id (-1 all cores,
  // 2 and 3 New 3DS cores) stops.
  if (processor != -2 && processor != 0 && processor != 1)
    hle_stop("CreateThread on processor %d", int(processor));
  if (!guest_range_ok(entry, 4) || stack_top < 8 || !guest_range_ok(stack_top - 8, 8))
    hle_stop("CreateThread entry 0x%08x stack 0x%08x outside guest memory", unsigned(entry),
             unsigned(stack_top));
  // guest_enter stores the entry at stack_top - 4 before the first guest instruction: a stack
  // top in read-only memory would fault there.
  if (!guest_range_writable(stack_top - 8, 8))
    hle_stop("CreateThread stack top 0x%08x: read-only memory", unsigned(stack_top));
  // Join the host threads that have exited since the last call, then free their signal
  // stacks: only now is no host thread left that could still be running on one.
  pthread_mutex_lock(&g_lock);
  Exited exited[kMaxThreads];
  const uint32_t exited_count = g_exited_count;
  memcpy(exited, g_exited, sizeof(Exited) * exited_count);
  g_exited_count = 0;
  pthread_mutex_unlock(&g_lock);
  for (uint32_t i = 0; i < exited_count; ++i) {
    if (pthread_join(exited[i].host, nullptr) != 0) hle_stop("CreateThread: cannot join an exited thread");
    free(exited[i].sigstack);
  }
  uint32_t slot = 1;
  while (slot < kMaxThreads && g_threads[slot] != nullptr) ++slot;
  if (slot == kMaxThreads) hle_stop("CreateThread: all %u thread-local blocks are in use", unsigned(kMaxThreads));
  memset(reinterpret_cast<void*>(kTlsBase + slot * kTlsSize), 0, kTlsSize);

  GuestThread* t = new GuestThread{};
  pthread_cond_init(&t->turn, nullptr);   // before its host thread can wait on it
  t->object = object_new(ObjKind::thread);
  t->object->p = t;
  t->object->a = next_thread_id();
  t->slot = slot;
  t->priority = priority;
  t->processor = processor;
  t->entry = entry;
  t->stack_top = stack_top;
  t->arg = arg;
  t->cont = Cont::start;
  object_retain(t->object);   // the running thread's own reference, as for the main thread
  pthread_mutex_lock(&g_lock);
  g_threads[slot] = t;
  // Joinable: CreateThread joins it after it has exited, before its signal stack is freed.
  if (pthread_create(&t->host, nullptr, thread_start, t) != 0) hle_stop("CreateThread: no host thread");
  make_ready(t);   // it runs when the caller next gives up the lock: threads_preempt() or a wait
  pthread_mutex_unlock(&g_lock);
  cpu->r[1] = handle_open(t->object);
  cpu->r[0] = kResultSuccess;
}

// svc 0x09 ExitThread. No arguments; does not return. The thread's object becomes signalled,
// which wakes whoever waits for the thread to end. The thread drops its own reference: the
// object goes with the last handle (or at once, if none is open). Its host thread and signal
// stack are reclaimed by the next CreateThread.
void svc_exit_thread(GuestCpu*) {
  pthread_mutex_lock(&g_lock);
  GuestThread* me = g_owner;
  // 3dbrew "Multi-threading", ExitThread: "When a thread exits, all mutex objects it owns are
  // released and made available to other threads." That release is not implemented, so the exit
  // stops instead of leaving the mutex locked, with its owner (KObject::p) naming this thread's
  // object, which object_release() below may free.
  if (me->mutexes != 0) hle_stop("ExitThread while holding %u mutex(es)", unsigned(me->mutexes));
  g_threads[me->slot] = nullptr;
  // The slot may be reused by a thread created later, which the audio frame or VBlank did not
  // wake: the exited thread leaves both sets of woken ones.
  g_audio_woken &= ~(1u << me->slot);
  g_vblank_woken &= ~(1u << me->slot);
  me->object->b = 1;
  me->object->p = nullptr;   // KObject::p of a thread is null once it has exited
  wake_waiters(me->object);
  object_release(me->object);
  if (me->slot != 0) g_exited[g_exited_count++] = Exited{me->host, me->sigstack};
  hand_over();
  pthread_mutex_unlock(&g_lock);
  pthread_cond_destroy(&me->turn);   // nobody waits on it: only its own thread ever does
  delete me;
  pthread_exit(nullptr);
}

// svc 0x0A SleepThread. In: r0 nanoseconds low, r1 high (signed). Out: nothing.
// The time is on the virtual clock: the thread wakes when GetSystemTick's count reaches its
// count now plus the time asked, rounded up to whole ticks.
// ASSUMPTION: 0 or less only gives the lock to a ready thread of the same or higher priority;
// flips if a saved page gives another meaning to a non-positive SleepThread.
void threads_sleep(int64_t ns) {
  pthread_mutex_lock(&g_lock);
  GuestThread* me = g_owner;
  if (ns > 0) {
    me->wake_at = g_ticks + ticks_from_ns(uint64_t(ns));
    me->sleeping = true;
    me->seq = ++g_seq;
    me->cont = Cont::sleep;
    hand_over();
  } else {
    me->cont = Cont::preempted;   // a yield: ready at once, nothing left to write
    make_ready(me);
    hand_over();
  }
  wait_for_turn(me);
  me->cont = Cont::running;
  pthread_mutex_unlock(&g_lock);
}

void svc_sleep_thread(GuestCpu* cpu) {
  threads_sleep(int64_t((uint64_t(cpu->r[1]) << 32) | cpu->r[0]));
}

// A poll yield: the calling thread spins on memory without a service call (a site patched in the
// loader). On the 3DS it holds the CPU until an interrupt lets a better thread in; here it gives
// the lock to the best ready thread of any priority, and with none ready the clock moves on to
// the next event as at any idle. After that event the poller is ready again (ready_pollers) and
// the best of the ready threads runs. Runs stay deterministic: nothing here depends on host
// time.
// ASSUMPTION: a poller lets lower-priority ready threads run before the clock moves (on the 3DS
// one on the same core would wait for the poller to block); flips if a game thread is seen to
// rely on a poller of higher priority holding it off.
void threads_poll_yield() {
  pthread_mutex_lock(&g_lock);
  GuestThread* me = g_owner;
  me->polling = true;
  me->seq = ++g_seq;
  me->cont = Cont::poll;
  hand_over();
  wait_for_turn(me);
  me->cont = Cont::running;
  pthread_mutex_unlock(&g_lock);
}

// --- savestates (state.h) ---------------------------------------------------------------------
// At the save point no thread holds the lock (g_owner is null), every one is parked in one of
// the calls that block - WaitSynchronizationN, ArbitrateAddress, SleepThread with time left - or
// has been made ready by this VBlank with its results written (finish_wait), and its GuestCpu is
// final: that is all a new host thread needs to continue it (guest_resume). A thread that never
// ran (start) or gave the lock to a better one (preempted) is ready, and a ready thread gets the
// lock before the clock may move, so neither is ever parked at a VBlank pair; they are refused
// by name all the same.
static_assert(sizeof(StateThread::wait) / sizeof(uint32_t) == kMaxWaitObjects);
static_assert(sizeof(StateThread) % 8 == 0 && sizeof(StateSched) % 8 == 0);

namespace {
const char* cont_name(Cont c) {
  static const char* const kNames[] = {"running", "start", "wait", "arbiter", "sleep", "preempted", "poll"};
  return unsigned(c) < 7 ? kNames[unsigned(c)] : "unknown";
}
// A poller (Cont::poll) is parked like a sleeper: nothing left to write, it goes on after its
// yield, at the word the yield's stub resumes at.
bool cont_saved(uint32_t c) {
  return c == uint32_t(Cont::wait) || c == uint32_t(Cont::arbiter) || c == uint32_t(Cont::sleep) ||
         c == uint32_t(Cont::poll);
}

pthread_cond_t g_resumed = PTHREAD_COND_INITIALIZER;   // a loaded thread's host thread is ready
uint32_t g_resume_pending = 0;
GuestCpu g_resume_cpu[kMaxThreads];   // a loaded thread's registers until its host thread has them
bool g_resume_timeout = false;        // idle_vblank_rest's timeout at the save point

// A loaded thread's host thread, as thread_start, but it continues inside its service call.
void* thread_resume_start(void* raw) {
  GuestThread* t = static_cast<GuestThread*>(raw);
  stack_t ss{};
  ss.ss_sp = malloc(kSignalStack);
  ss.ss_size = kSignalStack;
  if (ss.ss_sp == nullptr || sigaltstack(&ss, nullptr) != 0) hle_stop("state: no signal stack");
  t->sigstack = ss.ss_sp;
  g_cpu = g_resume_cpu[t->slot];
  g_cpu.guest_tls = kTlsBase + t->slot * kTlsSize;
  pthread_mutex_lock(&g_lock);
  t->cpu = &g_cpu;   // a waker writes here from now on
  if (--g_resume_pending == 0) pthread_cond_signal(&g_resumed);
  wait_for_turn(t);
  t->cont = Cont::running;
  pthread_mutex_unlock(&g_lock);
  guest_resume(t->entry);
}
}  // namespace

const char* threads_state_refusal() {
  static char why[96];
  if (g_threads[0] == nullptr) return "the main thread has exited";
  for (const GuestThread* t : g_threads) {
    if (t == nullptr || cont_saved(uint32_t(t->cont))) continue;
    snprintf(why, sizeof why, "thread slot %u is in continuation %s, which a state cannot hold",
             unsigned(t->slot), cont_name(t->cont));
    return why;
  }
  return nullptr;
}

void threads_state_account() {
  for (GuestThread* t : g_threads) {
    if (t == nullptr) continue;
    object_account(t->object);   // its own reference while it runs (threads_init, CreateThread)
    for (uint32_t i = 0; i < t->wait_count; ++i) object_account(t->wait[i]);
    object_account(t->arbiter);
  }
}

uint32_t threads_state_save(StateSched* sched, StateThread* out, bool timeout) {
  *sched = StateSched{};
  sched->ticks = g_ticks;
  sched->seq = g_seq;
  sched->vblank_k = g_vblank_k;
  sched->audio_k = g_audio_k;
  sched->vblank_woken = g_vblank_woken;
  sched->audio_woken = g_audio_woken;
  sched->frames = g_frames;
  sched->audio_frames = g_audio_frames;
  sched->audio_on = g_audio_on;
  sched->woke_other = g_woke_other;
  sched->timeout = timeout;
  uint32_t n = 0;
  for (const GuestThread* t : g_threads) {
    if (t == nullptr) continue;
    StateThread& s = out[n++];
    memset(&s, 0, sizeof s);
    s.slot = t->slot;
    s.object = state_index(t->object);
    s.priority = t->priority;
    s.processor = t->processor;
    s.seq = t->seq;
    s.wake_at = t->wake_at;
    s.ready = t->ready;
    s.sleeping = t->sleeping;
    s.timed = t->timed;
    s.polling = t->polling;
    s.cont = uint32_t(t->cont);
    s.wait_count = t->wait_count;
    for (uint32_t i = 0; i < t->wait_count; ++i) s.wait[i] = state_index(t->wait[i]);
    s.arbiter = state_index(t->arbiter);
    s.address = t->address;
    s.mutexes = t->mutexes;
    s.entry = t->entry;
    s.stack_top = t->stack_top;
    s.arg = t->arg;
    s.cpu = *t->cpu;     // final: whoever ends the block writes the results here (finish_wait)
    s.cpu.host_sp = 0;   // the new host thread's, set by guest_resume
  }
  return n;
}

const char* threads_state_check(const StateThread* threads, uint32_t n, const StateObject* objects,
                                uint32_t objects_n, const StateRange* ranges, uint32_t ranges_n,
                                StateExec exec) {
  static char why[128];
  uint32_t slots = 0;
  for (uint32_t k = 0; k < n; ++k) {
    const StateThread& s = threads[k];
    if (s.slot >= kMaxThreads || (slots >> s.slot & 1) != 0 || !cont_saved(s.cont) ||
        s.object == kStateNone || !state_index_ok(s.object, objects, objects_n, ObjKind::thread) ||
        s.wait_count > kMaxWaitObjects || s.ready > 1 || s.sleeping > 1 || s.timed > 1 ||
        s.polling > 1 || (s.polling == 1) != (s.cont == uint32_t(Cont::poll)) ||
        !state_index_ok(s.arbiter, objects, objects_n, ObjKind::arbiter))
      return "a thread record is malformed";
    for (uint32_t j = 0; j < k; ++j)
      if (threads[j].object == s.object) return "two thread records name one thread object";
    if ((s.arbiter != kStateNone) != (s.cont == uint32_t(Cont::arbiter))) {
      snprintf(why, sizeof why, "thread slot %u: its arbiter and continuation do not match",
               unsigned(s.slot));
      return why;
    }
    for (uint32_t i = 0; i < s.wait_count; ++i) {
      if (s.wait[i] >= objects_n) return "a thread record is malformed";
      const uint32_t kind = objects[s.wait[i]].kind;
      if (kind != uint32_t(ObjKind::event) && kind != uint32_t(ObjKind::thread) &&
          kind != uint32_t(ObjKind::semaphore) && kind != uint32_t(ObjKind::mutex))
        return "a thread record is malformed";
    }
    // The addresses, against what the code that stored them could have stored (the ranges are
    // the state's, already checked). guest_resume (entry.s) pushes pc onto the guest stack at
    // sp - 4, then pops it into the host's pc: unchecked, either runs or writes outside guest
    // memory. A saved thread is parked in an svc (cont_saved), so svc_common stored pc as the
    // word after that svc - in the image's executable segment - and svc_site as pc - 4.
    const GuestCpu& c = s.cpu;
    const char* field = nullptr;
    uint32_t value = 0;
    if (c.pc % 4 != 0 || c.pc <= exec.addr || c.pc - exec.addr >= exec.size || c.svc_site != c.pc - 4) {
      field = "pc";
      value = c.pc;
    } else if (c.sp % 4 != 0 || c.sp < 4 || !state_range_ok(ranges, ranges_n, c.sp - 4, 4, true)) {
      field = "sp";
      value = c.sp;
    } else if (c.guest_tls != kTlsBase + s.slot * kTlsSize) {
      // threads_state_resume and thread_resume_start set these two anew; the save wrote what
      // they set (threads_state_save).
      field = "thread-local block";
      value = c.guest_tls;
    } else if (c.host_sp != 0) {
      field = "host stack";
      value = c.host_sp;
    } else if (s.slot == 0 ? s.entry != 0 || s.stack_top != 0 || s.arg != 0
                           : !state_range_ok(ranges, ranges_n, s.entry, 4, false)) {
      // CreateThread's checks (entry readable; stack top 8-aligned with 8 writable bytes below);
      // the main thread has none of the three (threads_init).
      field = "entry";
      value = s.entry;
    } else if (s.slot != 0 && (s.stack_top % 8 != 0 || s.stack_top < 8 ||
                               !state_range_ok(ranges, ranges_n, s.stack_top - 8, 8, true))) {
      field = "stack top";
      value = s.stack_top;
    } else if (s.arbiter != kStateNone
                   ? !(state_range_ok(ranges, ranges_n, s.address, 4, false) ||
                       state_reservation_ok(s.address, 4))
                   : !(s.address == 0 ||
                       state_range_ok(ranges, ranges_n, s.address, 4, false) ||
                       state_reservation_ok(s.address, 4))) {
      // ArbitrateAddress checked guest_range_ok(address, 4): a waiting thread's address must
      // lie in a stored range or, when its heap or linear range was freed since, still in that
      // reservation. After SIGNAL a thread keeps the address the same way (and it is zero
      // before its first arbiter wait); a static range's address is still stored.
      field = "arbiter address";
      value = s.address;
    }
    if (field != nullptr) {
      snprintf(why, sizeof why, "thread slot %u: its %s 0x%08x is not one the run could have stored",
               unsigned(s.slot), field, unsigned(value));
      return why;
    }
    slots |= 1u << s.slot;
  }
  if ((slots & 1) == 0) return "the state has no main thread";
  return nullptr;
}

void threads_state_load(const StateSched& sched, const StateThread* threads, uint32_t n,
                        KObject* const* objects) {
  pthread_mutex_lock(&g_lock);
  g_ticks = sched.ticks;
  g_seq = sched.seq;
  g_vblank_k = sched.vblank_k;
  g_audio_k = sched.audio_k;
  g_vblank_woken = sched.vblank_woken;
  g_audio_woken = sched.audio_woken;
  g_frames = sched.frames;
  g_audio_frames = sched.audio_frames;
  g_audio_on = sched.audio_on != 0;
  g_woke_other = sched.woke_other != 0;
  g_resume_timeout = sched.timeout != 0;
  // The main thread hle_init made goes (its object went with objects_clear): slot 0 is the
  // saved one.
  GuestThread* first = g_threads[0];
  pthread_cond_destroy(&first->turn);
  delete first;
  for (GuestThread*& t : g_threads) t = nullptr;
  for (uint32_t k = 0; k < n; ++k) {
    const StateThread& s = threads[k];
    GuestThread* t = new GuestThread{};
    pthread_cond_init(&t->turn, nullptr);
    t->object = objects[s.object];
    t->object->p = t;
    t->slot = s.slot;
    t->priority = s.priority;
    t->processor = s.processor;
    t->seq = s.seq;
    t->wake_at = s.wake_at;
    t->ready = s.ready != 0;
    t->sleeping = s.sleeping != 0;
    t->timed = s.timed != 0;
    t->polling = s.polling != 0;
    t->cont = Cont(s.cont);
    t->wait_count = s.wait_count;
    for (uint32_t i = 0; i < s.wait_count; ++i) t->wait[i] = objects[s.wait[i]];
    t->arbiter = state_object(s.arbiter, objects);
    t->address = s.address;
    t->mutexes = s.mutexes;
    t->entry = s.entry;
    t->stack_top = s.stack_top;
    t->arg = s.arg;
    g_resume_cpu[s.slot] = s.cpu;
    g_threads[s.slot] = t;
  }
  // Continue this tree's thread-ID counter after the highest ID among the loaded thread objects
  // (including an exited thread whose handle is still open), so a later CreateThread cannot reuse
  // an ID a caller still holds.
  g_next_thread_id = 0;
  for (const KObject* o = objects_first(); o != nullptr; o = o->live_next)
    if (o->kind == ObjKind::thread && o->a > g_next_thread_id) g_next_thread_id = o->a;
  g_owner = nullptr;
  pthread_mutex_unlock(&g_lock);
}

// The main host thread continues slot 0; every other slot gets a host thread of its own. Once
// each of them points its GuestThread::cpu at its g_cpu (a waker may write there), the save
// point goes on exactly where the saving run went on: the frame's input, then hand_over's loop.
void threads_state_resume(uint32_t main_entry) {
  pthread_mutex_lock(&g_lock);
  GuestThread* main_thread = g_threads[0];
  g_cpu = g_resume_cpu[0];
  g_cpu.guest_tls = kTlsBase;
  main_thread->cpu = &g_cpu;
  for (GuestThread* t : g_threads) {
    if (t == nullptr || t == main_thread) continue;
    ++g_resume_pending;
    if (pthread_create(&t->host, nullptr, thread_resume_start, t) != 0) hle_stop("state: no host thread");
  }
  while (g_resume_pending != 0) pthread_cond_wait(&g_resumed, &g_lock);
  g_idle = true;
  KObject* input[kHidFrameEvents];
  for (uint32_t i = 0, n = hid_input_frame(g_frames, g_ticks, input); i < n; ++i) {
    input[i]->b = 1;
    wake_waiters(input[i]);
  }
  g_idle = false;
  for (GuestThread* t : g_threads)
    if (t != nullptr && t->ready) g_vblank_woken |= 1u << t->slot;
  bool alone = true;
  for (GuestThread* t : g_threads)
    if (t != nullptr && (t->sleeping || t->timed)) alone = false;
  idle_vblank_rest(alone, g_resume_timeout);
  hand_over_rest();
  if (g_owner != nullptr) {
    g_owner->ready = false;
    if ((g_vblank_woken >> g_owner->slot & 1) == 0) g_vblank_woken = 0;
    if ((g_audio_woken >> g_owner->slot & 1) == 0) g_audio_woken = 0;
    pthread_cond_signal(&g_owner->turn);
  }
  wait_for_turn(main_thread);
  main_thread->cont = Cont::running;
  pthread_mutex_unlock(&g_lock);
  guest_resume(main_entry);
}
