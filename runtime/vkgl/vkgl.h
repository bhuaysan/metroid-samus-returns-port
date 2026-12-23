// What vkgl offers beyond the gl* and egl* functions (docs/vulkan.md): its counts, the file of
// the pipeline cache, and the end by name.
#pragma once

#include <stdint.h>

namespace vkgl {

// Counts since the process started. Cheap, kept always; VKGL_STATS=1 prints them at exit.
struct Stats {
  uint64_t draws, passes, submits, pipelines, descriptor_sets;
  uint64_t ring_waits, ring_wait_ns;  // the CPU waited for a slot of the submission ring
  uint64_t finishes;                  // the CPU waited for a read-back, a query or glFinish
  uint64_t uploads, upload_bytes, uniform_bytes;
  // With VKGL_TIMESTAMPS=1: render passes timed and the GPU's time in them.
  uint64_t timed_passes, pass_gpu_ns;
};
const Stats& stats();

// The pipelines made since the last call, and the longest one's time.
struct PipelineTimes {
  uint64_t made, longest_ns, all_ns;
};
PipelineTimes take_pipeline_times();
void count_pipeline(uint64_t ns);  // vkgl's own

// Writes the pipeline cache's file now, when a pipeline was made since it was last written. Also
// done every few seconds by a thread of its own, and at exit. From any thread.
void save_pipeline_cache();

// The file the VkPipelineCache is read from when the device is opened and written to at exit
// (also the environment variable VKGL_PIPELINE_CACHE). Before eglInitialize.
void set_pipeline_cache(const char* path);

// A window's native handle on the host, where the surfaces are VK_EXT_headless_surface's: what
// eglCreateWindowSurface takes there, and must outlive the surface. On Android it is the
// ANativeWindow.
struct HeadlessWindow {
  uint32_t width, height;
  bool lost;  // the next acquire answers as for a surface that is gone
};

// For the tests: glReadPixels of a window gives the rows as the display takes them (the top one
// first) instead of GL's (the bottom one first).
void read_window_rows_as_shown(bool on);

// Called with the line of a stop, before the process ends: for the app to keep it.
void set_stop_handler(void (*handler)(const char* line));

// Prints `vkgl: STOP <call> <what>` on stderr and ends the process with exit code 3.
[[noreturn]] void stop(const char* call, const char* format, ...)
    __attribute__((format(printf, 2, 3)));

}  // namespace vkgl
