// The pair thread (fshader.h set_pair_queue): the linked programs a draw asks for and the
// binary cache does not hold yet are linked here, off the render thread, one after another,
// and saved under the key the draw looks them up by (fshader::prelink_pair); until a pair's
// binary is there the draw path uses its separable pipeline.
//
// The thread has its own EGL context, in no share group, on a 16x16 pbuffer (or on no surface
// where the display offers no pbuffer config, EGL_KHR_surfaceless_context, listed in
// docs/reference/SOURCES.md): the hand-off is the binary file, written whole by its rename
// (rename(2), listed in docs/reference/SOURCES.md; fshader.cpp save_binary), and a counter the
// render thread reads with acquire (fshader.cpp g_pairs_ready). It runs at the lowest priority
// and on every core the process may use, so that it takes only what the render thread, the
// guest and the audio leave.
// ASSUMPTION: a link in another context of the process does not hold a lock of the driver that
// the render thread's draws wait on; flips if a run with links in flight shows the render
// thread's frames late while their CPU time is not higher.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace pairlink {

// Starts the thread on EGL display `display` (an EGLDisplay, initialised: the render thread's);
// fshader::set_pair_queue(queue) is the caller's. `delay_ms` waits that long before each link (0
// for none; callers that want pairs to stay pending for several frames set it). False, with the
// reason in `why`, when it is running already or the thread cannot be made; the context is made
// on the thread, and when that fails the thread ends, says so through the log and every pair
// stays pending.
bool start(void* display, uint32_t delay_ms, char* why, size_t why_size);
// Ends the thread: the link in flight is finished (it cannot be interrupted), the queue's others
// are dropped. Call it after the last draw that may queue, before the display is terminated.
void stop();
// fshader::PairQueue: copies the pair and queues it; a key queued before is not queued again.
void queue(uint64_t key, const char* vertex, const char* fragment);

// Each pair the thread ends with: its key, the time of its compile, link and save, and whether
// its binary is saved; key 0 with `ok` false when the thread has no context (then once, `ms` 0).
using Log = void (*)(uint64_t key, double ms, bool ok);
void set_log(Log log);

struct Counts {
  uint32_t queued, linked, failed, dropped;  // dropped: still queued when stopped
  double ms_sum, ms_max;
};
Counts counts();

}  // namespace pairlink
