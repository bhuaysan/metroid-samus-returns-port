// What vkgl offers beyond the gl* and egl* functions (docs/vulkan.md): its counts, the file of
// the pipeline cache, and the end by name.
#pragma once

#include <stdint.h>

namespace vkgl {

// On this thread, request room for pairs during surface creation, or a nonblocking
// acquire of the second buffer during the first swap. Clear after the EGL call.
void pair_swaps(bool enabled);

// Counts since the process started. Cheap, kept always; VKGL_STATS=1 prints them at exit.
struct Stats {
  uint64_t draws, passes, submits, pipelines, descriptor_sets;
  uint64_t bound_submits;  // those of `submits` made because one had collected too much
  uint64_t ring_waits, ring_wait_ns;  // the CPU waited for a slot of the submission ring
  uint64_t finishes;                  // the CPU waited for a read-back, a query or glFinish
  uint64_t uploads, upload_bytes, uniform_bytes;
  // With VKGL_TIMESTAMPS=1: render passes timed and the GPU's time in them.
  uint64_t timed_passes, pass_gpu_ns;
};
const Stats& stats();

// The pipelines the draws made since the last call: how many, the longest one's time, how many of
// them were in the list (and not made ahead), and the draws that waited for one a thread of
// start_pipelines() was making.
// `made` includes those the threads of set_draw_threads() made for draws, each with its own time
// in `all_ns` and `longest_ns`. `held`: the times a submission stopped the drawing thread for
// such a one, `held_ns` for how long in all.
struct PipelineTimes {
  uint64_t made, longest_ns, all_ns, listed, waits, wait_ns, longest_wait_ns;
  uint64_t held, held_ns, longest_held_ns;
};
PipelineTimes take_pipeline_times();
void count_pipeline();  // vkgl's own

// Writes the pipeline cache's file now, when a pipeline was made since it was last written, and
// the pipeline list's when it changed. Also done every few seconds by a thread of its own, and at
// exit. From any thread.
void save_pipeline_cache();

// The file the VkPipelineCache is read from when the device is opened and written to at exit
// (also the environment variable VKGL_PIPELINE_CACHE). Before eglInitialize. With `read` false
// the cache starts empty and the file is only written.
void set_pipeline_cache(const char* path, bool read = true);

// The file that lists the pipelines the runs made (also VKGL_PIPELINE_LIST). Before
// eglInitialize. With `read` false the list starts empty.
void set_pipeline_list(const char* path, bool read = true);
bool has_pipeline_list();  // vkgl's own

// Makes the pipelines of the list on `threads` threads (once a process; after eglInitialize).
// wait_pipelines(): true when they are all done, waiting at most `ms`. A draw meanwhile waits
// only for its own pipeline. stop_pipelines(): no more are started and the threads are ended
// (also done at exit).
void start_pipelines(unsigned threads);
bool wait_pipelines(unsigned ms);
void stop_pipelines();
struct PipelinesAhead {
  uint32_t listed, made, failed;
  uint64_t ns, longest_ns;  // from start to the last one (0 while running); the longest one's
};
PipelinesAhead pipelines_ahead();

// A draw whose pipeline is not there is recorded all the same and its pipeline made on `threads`
// threads (3 unless set; also the environment variable VKGL_DRAW_THREADS), so that several new
// ones of a submission are made at the same time; the submission waits for them. 0: each is made
// in its draw.
void set_draw_threads(unsigned threads);

// A developer's, before start_pipelines() (also the environment variable
// VKGL_PIPELINE_PROFILE="what[,first[,count]]"): instead of making the listed pipelines on
// threads, start_pipelines() makes `count` of them from `first` on the calling thread, from empty
// pipeline caches, and logs where the time went. `what` is a set of bits
// (gl_pipeline_profile.cpp), 0 for none. They are not kept.
void set_pipeline_profile(unsigned what, uint32_t first = 0, uint32_t count = 1024);

// A window's native handle on the host, where the surfaces are VK_EXT_headless_surface's: what
// eglCreateWindowSurface takes there, and must outlive the surface. On Android it is the
// ANativeWindow.
struct HeadlessWindow {
  uint32_t width, height;
  bool lost;  // the next acquire answers as for a surface that is gone
  // Set at each present: the display time asked for with it (0: none).
  int64_t asked = 0;
};

// For the tests: eglPresentationTimeANDROID on a window surface also where the driver has no
// display timing and eglGetProcAddress does not offer it.
void ask_present_time(void* egl_surface, int64_t time);

// For the tests: glReadPixels of a window gives the rows as the display takes them (the top one
// first) instead of GL's (the bottom one first).
void read_window_rows_as_shown(bool on);

// The GPU's time pass by pass over the next `frames` frames (trace.h): after the last of them the
// GPU is waited for and a table is logged. trace_frame() marks the end of a frame.
void trace_passes(uint32_t frames);
void trace_frame();

// Called with the line of a stop, before the process ends: for the app to keep it.
void set_stop_handler(void (*handler)(const char* line));

// Prints `vkgl: STOP <call> <what>` on stderr and ends the process with exit code 3.
[[noreturn]] void stop(const char* call, const char* format, ...)
    __attribute__((format(printf, 2, 3)));

}  // namespace vkgl
