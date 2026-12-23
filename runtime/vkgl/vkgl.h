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

// The file the VkPipelineCache is read from when the device is opened and written to at exit
// (also the environment variable VKGL_PIPELINE_CACHE). Before eglInitialize.
void set_pipeline_cache(const char* path);

// Prints `vkgl: STOP <call> <what>` on stderr and ends the process with exit code 3.
[[noreturn]] void stop(const char* call, const char* format, ...)
    __attribute__((format(printf, 2, 3)));

}  // namespace vkgl
