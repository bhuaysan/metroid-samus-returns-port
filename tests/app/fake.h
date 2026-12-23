// The host test seam of the app's native code: app/jni/*.cpp compile unchanged against the
// stand-in headers in tests/app/fake/ (AAudio, liblog; for app.cpp also EGL, JNI and the native
// window) and the stubs in tests/app/fake_*.cpp, which the tests steer and inspect through this
// header.
#pragma once

#include <aaudio/AAudio.h>
#include <stddef.h>
#include <stdint.h>

namespace fake {

// --- liblog (fake_audio.cpp) ---------------------------------------------------------------
// Every line logged so far, in order; a line stays valid for the run of the test.
int log_count();
const char* log_line(int i);
// The first line from `from` on that starts with `prefix` (its index in *at when given), waiting
// up to `ms` milliseconds for it; nullptr when none came.
const char* log_wait(const char* prefix, int ms, int from = 0, int* at = nullptr);
// How many lines start with `prefix`.
int log_lines(const char* prefix);

// --- AAudio (fake_audio.cpp) ---------------------------------------------------------------
// Streams opened and not yet closed; of those, started and not stopped. streams_opened() and
// stream_at() count opens, also those that reused a slot.
int streams_open();
int streams_running();
int streams_opened();  // in total
// The stream opened last (nullptr before the first).
AAudioStream* stream_last();
// The n-th stream opened (0-based), nullptr when there is none.
AAudioStream* stream_at(int n);
bool stream_closed(AAudioStream* s);
// Every data callback from now on takes at least `us` microseconds (0: none).
void callback_delay_us(int us);
// The next `n` openStream calls fail.
void fail_opens(int n);
// Calls the stream's error callback on this thread. Refused (false) once the stream is closed:
// the fake itself makes no callback on a closed stream (fire_error_late models one in flight).
bool fire_error(AAudioStream* s);
// Calls the error callback of the n-th stream opened (0-based), with the stream and the userData
// it was opened with, even when it is closed: an error callback that was in flight across
// AAudioStream_close.
void fire_error_late(int n);
// From now on an open takes the slot (the address) of the stream closed last, if any.
void reuse_closed(bool reuse);
// Called at the start of each openStream, outside the fake's lock, with the number of streams
// opened so far (a test may sleep in it to hold a reopen there).
void on_open(void (*hook)(int n));
// requestPause calls so far (a paused stream counts as not running).
int pauses();
// requestFlush calls that the fake took (on a paused stream) so far.
int flushes();
// Called inside AAudioStream_requestStart, after the stream counts as started.
void on_start(void (*hook)(AAudioStream* s));
// Calls the stream's data callback for `frames` output frames into `out` (2 x frames s16).
// Refused (false) unless the stream is open and started.
bool pull(AAudioStream* s, int16_t* out, int32_t frames);
// Callbacks the fake was asked to make on a closed stream (always refused; a test fails on any),
// and requestStop or close calls on a stream already closed.
int calls_after_close();

// --- EGL, the native window, the replay library (fake_platform.cpp; app.cpp only) ------------
// Each counted from its creation to its release.
int windows_live();
int egl_surfaces_live();
int egl_contexts_live();
int sessions_live();
int frames_replayed();  // session_frame() calls
// session_open() returns nullptr from now on (the app's "out of memory").
void session_fails(bool fails);
// session_save() (the renderer's part of a savestate, one line "fake renderer <frame>")
// fails from now on; the files it wrote so far. session_open_state() reads that line.
void renderer_save_fails(bool fails);
int renderer_saves();
// EGL misuses so far - a window surface made on a released window, a swap or a
// makeCurrent on a destroyed surface, a surface destroyed while a thread has it current.
int egl_misuse();
// EGL_KHR_surfaceless_context is missing from now on (eglMakeCurrent without a surface fails).
void no_surfaceless(bool none);
// From now on the OpenGL ES context lacks what the renderer needs (glcompat::prepare fails: a 3.1
// context without GL_EXT_copy_image).
void gles_lacking(bool lacking);
// Each part of the depth check (--ei depthcheck 1: 16 parts) takes `ms` milliseconds from now on.
void depth_check_ms(int ms);
// GL_EXT_disjoint_timer_query from now on: 0 missing (the default), 1 present, 2
// present and its begin fails with GL_INVALID_OPERATION (the RG DS on a surfaceless context).
// session_frame() fails (2) when GL's error flag is set, as the replay does.
void timer(int mode);
// Each eglSwapBuffers takes `ms` milliseconds from now on (a swap that waits for a refresh).
void swap_ms(int ms);
int swaps();  // eglSwapBuffers calls so far
// session_frame() calls before the last swap; the most frames replayed from one present to the
// next (1 when every frame is shown).
int frames_at_last_swap();
int most_frames_per_present();
// Whether a swap followed the n-th session_frame() call (1 is the first frame).
bool frame_shown(int n);
// Each session_frame() takes `ms` milliseconds from now on (a replay slower than the guest).
void frame_ms(int ms);
// From now on CLOCK_MONOTONIC in this process (clock_gettime, so the app, the fake display and
// the test) stands still and the render thread alone moves it, so no check of it depends on when
// the host runs a thread: session_frame() call n (from 0) begins at the earliest n refreshes of
// 60 Hz plus -8 to +8 ms after 50 ms from the refresh that follows this call (the frame's
// arrival, as the "paced" guest publishes it); frame_ms() and sleep_until() move it on and do not
// sleep. The guest is then "stepped" (fake_guest.cpp). Call it before the run starts.
void virtual_clock();
// Sleeps until CLOCK_MONOTONIC `ns`; on the virtual clock, moves it there.
void sleep_until(int64_t ns);
// Every window surface is `w` x `h` from now on (eglQuerySurface; default
// 640x480, the RG DS's panels).
void surface_size(int w, int h);
// From now on frames 1, 1 + n, 1 + 2n, ... change the screens (session_screen_changes;
// default 1, every frame), the others leave them as they were.
void screen_change_every(int n);
// From now on the bottom screen changes only at the 1st, (1 + m)th, (1 + 2m)th, ... change of the
// screens (session_screen_changes_of; default 1, at every one); the top screen at every one.
void bottom_change_every(int m);
// Frames `from` to `from + len - 1` (session_frame() calls, from 1) change nothing - a
// load pause of the game's - and the frames after them change the screens as before, `len` later.
void screen_pause(int from, int len);
// session_frame() call n (from 0) stops (returns 3, a STOP); -1 never.
void stop_at_frame(int n);
// In frame n (the replay's frame number) a draw of kind `kind` stops: "pica: STOP fake
// draw kind <kind> frame <n>" - left out when the app called session_leave_out_draws() (the
// player's build), the frame's STOP (3) otherwise. Up to 8; draw_stops_clear() removes them.
// The test hook (session_force_draw_stop) stops the same way, with the replay's line.
void draw_stop_at(int n, int kind);
void draw_stops_clear();
// EGL_ANDROID_get_frame_timestamps from now on: 0 missing (the default), 1 present. The
// fake display refreshes every 16.67 ms of CLOCK_MONOTONIC from 0 and shows each swapped frame at
// the first refresh after its swap; its present time is EGL_TIMESTAMP_PENDING_ANDROID until then.
// 2: the same, but frames 3 and 4, 7 and 8, ... of a surface are shown 16 refreshes later.
void frame_timestamps(int mode);
// (Mode 3: every frame of even id shown 16 refreshes later.)
// With frame_timestamps, the display holds every frame swapped in the next `ms`
// milliseconds (their present times pending) and shows the last one of each surface at the
// first refresh after that; the others it never shows, and they stay pending - as the RG DS's
// top display does after a power wake.
void display_hold(int ms);
// As display_hold, but only the windows made from the Java surface `surface`
// (the object the test hands start() and resume()) hold their frames; the other screen's are shown.
void display_hold_screen(const void* surface, int ms);
// The nice value getpriority reads for a thread or process nobody set (0 by
// default; the RG DS's render thread has -10).
void nice_default(int value);
// The setpriority calls app.cpp made (fake_platform.cpp stands in for it): copies up
// to `max` of them, in order, the thread or process and the nice value, and returns how many.
int nice_calls(int* who, int* value, int max);
// The sched_setaffinity calls app.cpp made (pid 0 recorded as the calling thread), in
// order, as (thread or process, mask bits); and a thread's or process's mask now (cores 0-3 if
// never set).
int affinity_calls(int* who, unsigned* bits, int max);
unsigned affinity_of(int who);
// The mask sched_getaffinity reads for a thread or process nobody set (cores
// 0-3, 0xf, by default; another device's render thread may have more or other cores).
void affinity_default(unsigned bits);
// How many setpriority and sched_setaffinity calls app.cpp had made when it
// last called posix_spawn (-1 each before the first spawn).
void at_spawn(int* nice_calls, int* affinity_calls);
// With frame_timestamps(1), EGL_ANDROID_presentation_time and the compositor's timing
// (1) or not (0, the default): a composition starts 8 ms before each refresh, and a swapped frame
// is shown at the first refresh whose composition starts after the swap and that is at or after
// its presentation time. presentation_times() copies up to `max` of the times given so far, in
// order, and returns how many were given.
// (2) the same, but the display ignores the presentation times (each frame at
// the first refresh it can reach); (3) each frame one refresh after the one (1) would show it at;
// (4) as (1), but every compositor timing query fails (EGL_FALSE).
// (5) as (1), but every 20th frame of a surface (ids 20, 40, ...) two refreshes later.
// (6) as (1), but of a surface's frames given a presentation time the 9th,
// 10th and 11th of every 10 (counting from 1: 9, 10, 11, 19, 20, 21, ...) are shown a refresh
// earlier, later and earlier than (1) would: an early picture, a late one, an early one.
void present_queue(int mode);
// A display whose present times are told late, as VK_GOOGLE_display_timing's are: a frame's time
// is pending until `presents` later frames of its surface were swapped, and the extensions name
// EGL_VKGL_late_present_times. 0 (the default): told when shown.
void late_times(int presents);
// The choreographer (vsync.h, fake_choreographer.cpp): 0 the platform has none (the default),
// 1 a callback at every refresh of the fake display, its timelines' present times the refreshes
// and their deadlines 8 ms before, 2 one that never calls. With 1 or 2, EGL offers no compositor
// timing but vkgl's refresh period. `stops_after_ms` not 0: no callback from that far ahead on.
void choreographer(int mode, int stops_after_ms = 0);
bool has_choreographer();
int presentation_times(int64_t* out, int max);
// How many swaps so far were given a presentation time less than `ns` after the swap itself.
int queue_leads_below(int64_t ns);
// How many times app.cpp asked the frame timestamps (eglGetFrameTimestamps
// or its supported query) for a name other than the display present time (0x343A).
int timestamp_names_asked();
// The calls of EGL_ANDROID_get_frame_timestamps' and
// EGL_ANDROID_presentation_time's entry points and of eglSurfaceAttrib, in order, one line each
// (fake_platform.cpp, g_ext_calls): how many so far, and line k copied into out.
int egl_ext_calls();
bool egl_ext_call(int k, char* out, size_t n);
// eglChooseConfig returns the configs `first` to `n` - 1 (n 1-3, default 3; first default 0) of
// 10/10/10/2, 8/8/8/8, 8/8/8/0 (R/G/B/A) in that order; window_config() is the index of the one
// the last window surface was made with (-1: none yet).
void configs(int n, int first = 0);
int window_config();
// With frame_timestamps, EGL_RENDERING_COMPLETE_TIME_ANDROID is supported and
// each frame's rendering completes `ms` after its swap (pending until then), and the frame is
// shown no earlier than that (as if swapped then); -1 (the default):
// not supported.
void render_done(int ms);
// The top screen's first texture is `w` texels across (twice its rows tall), the later ones the
// size the renderer would give; 0 (the default): all the usual size.
void first_top_width(int w);
// With frame_timestamps, the compositor's times (latch, first and last
// composition start, first composition GPU finished; 0x3436-0x3439) are supported: a frame is
// latched and composed kLatency before the refresh present_queue would show it at; (1) the display
// composes it (GPU finished 0); (2) the GPU does, finishing 2 ms after the start; (3) the GPU does,
// finishing 5 ms after that refresh, and the frame is shown a refresh later. 0 (the default): not
// supported.
void compositor(int mode);

// The text of the last fragment shader compiled (nullptr before): the blit's.
const char* blit_fragment();
// glClear calls made with the scissor test on (R3's counter draws its digits so).
int scissor_clears();
// The blit's draws (app.cpp present(): one glDrawArrays each) with the uniforms set before them:
// `size` (sx, sy), `place` (pw, ph) and `reduce`; -1 matches any value.
int blit_draws(int sx, int sy, int pw, int ph, int reduce);

// --- the sensors and their looper (fake_sensor.cpp; app.cpp's motion.cpp) ---
// Whether the gyroscope and the accelerometer exist (both by default).
void sensors_present(bool gyro, bool accel);
// One event of `type` (ASENSOR_TYPE_GYROSCOPE, _ACCELEROMETER) into the queue; refused (false)
// when there is no queue or that sensor is not enabled - a disabled sensor reports nothing.
bool sensor_push(int type, int64_t t_ns, float x, float y, float z);
bool sensor_enabled(int type);
// Waits up to `ms` for the sensor to be enabled and its event rate set (on) or disabled; true
// when it is.
bool sensor_wait_enabled(int type, bool on, int ms);
int sensor_rate_us(int type);  // the rate setEventRate set while enabled, 0 when off
int sensor_enables();          // enableSensor calls so far
int sensor_queues_live();      // event queues made and not destroyed
// Misuses so far: a second queue, setEventRate before enableSensor or below the minimum delay, a
// queue destroyed with a sensor still on or twice.
int sensor_misuse();
// The next ASensorEventQueue_getEvents call takes `ms` first (a slow HAL).
void sensor_stall(int ms);
// The keys the app gave fshader::preload (its last call; held until the run's
// end), their count, or 0xFFFFFFFF when it never called it; and the pair loads draws make (told
// to the app's load log at the run's end, before it writes its list; the arrays must outlive it).
uint32_t preloaded(uint64_t* keys, uint32_t cap);
void preload_draws(const char* const* stages, const uint64_t* keys, uint32_t n);
// How often the last fshader::preload asked the app's room function (0: it gave none).
uint32_t preload_room_asks();
// A link in play as fshader::Cache::get reports one, through the log the app set
// (fshader::set_link_log); false while none is set.
bool link_log(const char* stage, uint64_t glsl_hash, uint64_t key, double ms);
// The pair thread's starts and stops so far (pairlink.h), and whether a pair queue is
// set now (fshader::set_pair_queue).
void pair_thread(int* starts, int* stops, bool* queue_set);

}  // namespace fake
