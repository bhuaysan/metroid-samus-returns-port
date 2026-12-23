// The graphics pipelines by what they are made of, the list of those earlier runs made and the
// threads that make them again before play (docs/vulkan.md, "Pipelines before play").
#pragma once

#include <string>
#include <vector>

#include "vk.h"
#include "shader.h"

namespace vkgl {

constexpr uint32_t kPipelineAttribs = 16, kPipelineColours = 2;  // state.h's kAttribs, kColours

// Everything of a draw's pipeline that is not its two shaders or dynamic state. It is written
// into the list's file: a change here changes the file's version (gl_pipelines.cpp).
struct Key {
  uint8_t format[kPipelineAttribs];  // VkFormat of each input of the vertex stage, in their order
  uint8_t colour[kPipelineColours];
  uint8_t depth, topology;
  uint32_t blend;  // factors and equations
  uint8_t masks, blend_on, capture, colours;
};
static_assert(sizeof(Key) == 28, "no padding: the key is hashed and compared as bytes");

inline uint64_t fnv(const void* p, size_t n, uint64_t h = 0xCBF29CE484222325u) {
  for (size_t i = 0; i < n; ++i) h = (h ^ static_cast<const uint8_t*>(p)[i]) * 0x100000001B3u;
  return h;
}

// What names a pipeline in every run: the FNV-1a of each stage's GLSL (of the SPIR-V that records
// the transform feedback, for a capturing one) and the key.
struct PipelineId {
  uint64_t vertex, fragment;
  Key key;
  uint32_t zero = 0;  // the id is hashed and compared as bytes: no padding
};
static_assert(sizeof(PipelineId) == 48);

// How make_pipeline() makes one, when not as a draw does: the profile's (gl_pipeline_profile.cpp).
struct PipelineHow {
  VkPipelineCache cache;
  VkPipelineCreateFlags flags = 0;
  VkPipelineCreationFeedback all = {}, stage[2] = {};  // filled in: vertex, fragment
};
// gl_draw.cpp. Any thread; `fragment` is the joined one. VK_NULL_HANDLE with *result on failure.
VkPipeline make_pipeline(VkShaderModule vertex, VkShaderModule fragment,
                         const std::vector<Variable>& inputs, const Key& key, VkResult* result,
                         PipelineHow* how = nullptr);

// gl_pipeline_profile.cpp: a developer's table of where the time of the listed pipelines goes
// (vkgl.h, set_pipeline_profile), on the calling thread.
struct ProfileJob {
  const std::string *vertex, *fragment;  // GLSL
  Key key;
};
void profile_pipelines(const std::vector<ProfileJob>& jobs, unsigned what, uint32_t first,
                       uint32_t count);

// A pipeline a draw asked for that a thread is making or will make.
struct PipelineJob;

// The drawing thread's. True with the pipeline of `id` when there is one: made ahead, or by an
// earlier draw, and waited for when a thread is making it. False: the caller makes it and hands
// it to pipeline_made(). The pipelines are kept until the process ends.
// False with *later set: a job of pipeline_later() is at it already.
bool pipeline_take(const PipelineId& id, VkPipeline* out, PipelineJob** later);
// After pipeline_take() said false: whether draws may be recorded before their pipeline is there.
// Not for the process's first (what a driver constructs then must be before the threads' atexit),
// nor with no threads asked for (vkgl.h, set_draw_threads).
bool pipeline_may_wait();
// Hands the making of `id` to the threads. The modules live until the next submit.
PipelineJob* pipeline_later(const PipelineId& id, VkShaderModule vertex, VkShaderModule fragment,
                            const std::vector<Variable>& inputs, const std::string& vertex_glsl,
                            const std::string& fragment_glsl);
// The job's pipeline: made here when no thread has started it, else waited for.
VkPipeline pipeline_wait(PipelineJob* job);
// `vertex`, `fragment`: the stages' GLSL, which the list keeps (empty: not listed). `ns`: the
// time the draw took to make it.
void pipeline_made(const PipelineId& id, VkPipeline pipeline, uint64_t ns,
                   const std::string& vertex, const std::string& fragment);
// Writes the list's file when it changed (vk.cpp's save_pipeline_cache()).
void save_pipeline_list();

}  // namespace vkgl
