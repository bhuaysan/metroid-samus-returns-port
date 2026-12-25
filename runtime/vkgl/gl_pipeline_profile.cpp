// A developer's table of where the time of the listed pipelines goes (vkgl.h,
// set_pipeline_profile; docs/vulkan.md, "Pipelines before play"). One thread, and for every
// measurement an empty VkPipelineCache of its own unless said otherwise. The pipelines are
// destroyed again. The bits of `what`:
//   1  GLSL to SPIR-V, the join, the modules, the pipeline, and inside it each stage's time by
//      the driver's creation feedback; the same pipeline once more from another empty cache
//      (does the driver keep something of its own?)
//   2  all pipelines from one cache, in their order: what a stage seen before costs
//   4  the stages apart: the vertex stage with a fragment stage of one constant, the fragment
//      stage with a vertex stage that writes zeros, then the pipeline, all from one cache
//   8  VK_PIPELINE_CREATE_DISABLE_OPTIMIZATION_BIT, then the same pipeline optimised
//  16  the pipelines on 1, 2, 3 and 4 threads at once, each from an empty cache: the wall time
#include <GLES3/gl3.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include <atomic>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

#include "pipelines.h"

namespace vkgl {
namespace {

double now_ms() {
  timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return double(t.tv_sec) * 1e3 + double(t.tv_nsec) / 1e6;
}

VkShaderModule module_of(const std::vector<uint32_t>& spirv) {
  VkShaderModuleCreateInfo ci = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  ci.codeSize = spirv.size() * 4, ci.pCode = spirv.data();
  VkShaderModule m = VK_NULL_HANDLE;
  check(vk.vkCreateShaderModule(dev.device, &ci, nullptr, &m), "vkCreateShaderModule");
  return m;
}

VkPipelineCache empty_cache() {
  VkPipelineCacheCreateInfo ci = {VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
  VkPipelineCache c = VK_NULL_HANDLE;
  check(vk.vkCreatePipelineCache(dev.device, &ci, nullptr, &c), "vkCreatePipelineCache");
  return c;
}

struct Timed {
  double wall = 0, all = 0, vertex = 0, fragment = 0;
  bool hit_v = false, hit_f = false, hit = false;
};

Timed one(VkShaderModule vs, VkShaderModule fs, const std::vector<Variable>& inputs,
          const Key& key, VkPipelineCache cache, VkPipelineCreateFlags flags = 0) {
  PipelineHow how;
  how.cache = cache, how.flags = flags;
  VkResult result = VK_SUCCESS;
  const double t0 = now_ms();
  const VkPipeline p = make_pipeline(vs, fs, inputs, key, &result, &how);
  Timed t;
  t.wall = now_ms() - t0;
  check(result, "vkCreateGraphicsPipelines");
  vk.vkDestroyPipeline(dev.device, p, nullptr);
  const auto ms = [](const VkPipelineCreationFeedback& f) {
    return f.flags & VK_PIPELINE_CREATION_FEEDBACK_VALID_BIT ? double(f.duration) / 1e6 : -1.0;
  };
  const auto hit = [](const VkPipelineCreationFeedback& f) {
    return (f.flags & VK_PIPELINE_CREATION_FEEDBACK_APPLICATION_PIPELINE_CACHE_HIT_BIT) != 0;
  };
  t.all = ms(how.all), t.vertex = ms(how.stage[0]), t.fragment = ms(how.stage[1]);
  t.hit = hit(how.all), t.hit_v = hit(how.stage[0]), t.hit_f = hit(how.stage[1]);
  return t;
}

Timed alone(VkShaderModule vs, VkShaderModule fs, const std::vector<Variable>& inputs,
            const Key& key, VkPipelineCreateFlags flags = 0) {
  const VkPipelineCache cache = empty_cache();
  const Timed t = one(vs, fs, inputs, key, cache, flags);
  vk.vkDestroyPipelineCache(dev.device, cache, nullptr);
  return t;
}

const char* glsl_type(uint32_t type) {
  switch (type) {
    case GL_FLOAT: return "float";
    case GL_FLOAT_VEC2: return "vec2";
    case GL_FLOAT_VEC3: return "vec3";
    case GL_FLOAT_VEC4: return "vec4";
    case GL_INT: return "int";
    case GL_UNSIGNED_INT: return "uint";
    default: return nullptr;
  }
}

struct Prepared {
  Module v, f;
  std::vector<uint32_t> joined;
  VkShaderModule vs = VK_NULL_HANDLE, fs = VK_NULL_HANDLE;
  double vertex_ms, fragment_ms, join_ms, modules_ms;
};

bool prepare(const ProfileJob& job, Prepared* p) {
  std::string log;
  double t0 = now_ms();
  const bool v = compile(Stage::kVertex, job.vertex->c_str(), &p->v, &log);
  double t1 = now_ms();
  const bool f = v && compile(Stage::kFragment, job.fragment->c_str(), &p->f, &log);
  double t2 = now_ms();
  if (!f || !join(p->v, p->f, &p->joined, &log)) return false;
  if (p->v.inputs.size() > kPipelineAttribs) return false;
  for (uint32_t i = 0; i < kPipelineAttribs; ++i)
    if ((job.key.format[i] != 0) != (i < p->v.inputs.size())) return false;
  const double t3 = now_ms();
  p->vs = module_of(p->v.spirv), p->fs = module_of(p->joined);
  p->vertex_ms = t1 - t0, p->fragment_ms = t2 - t1, p->join_ms = t3 - t2;
  p->modules_ms = now_ms() - t3;
  return true;
}

void release(Prepared& p) {
  if (p.vs != VK_NULL_HANDLE) vk.vkDestroyShaderModule(dev.device, p.vs, nullptr);
  if (p.fs != VK_NULL_HANDLE) vk.vkDestroyShaderModule(dev.device, p.fs, nullptr);
}

// The stages alone: see above.
void split(uint32_t i, const Prepared& p, const Key& key) {
  std::string plain = "#version 310 es\nprecision highp float;\n"
                      "layout(location = 0) out vec4 c;\nvoid main() { c = vec4(0.0); }\n";
  std::string zeros = "#version 310 es\nprecision highp float;\n", body;
  for (const Variable& o : p.v.outputs) {
    const char* t = glsl_type(o.type);
    if (t == nullptr) return say("vkgl: profile %u split: a varying of type 0x%x", i, o.type);
    const bool whole = o.type == GL_INT || o.type == GL_UNSIGNED_INT;
    zeros += std::string(whole ? "flat " : "") + "out " + t + " " + o.name + ";\n";
    body += "  " + o.name + " = " + t + "(0);\n";
  }
  zeros += "void main() {\n  gl_Position = vec4(0.0);\n" + body + "}\n";
  Module pf, zv;
  std::string log;
  std::vector<uint32_t> joined;
  if (!compile(Stage::kFragment, plain.c_str(), &pf, &log) ||
      !compile(Stage::kVertex, zeros.c_str(), &zv, &log) || !join(zv, p.f, &joined, &log))
    return say("vkgl: profile %u split: %s", i, log.c_str());
  const VkShaderModule plain_fs = module_of(pf.spirv), zero_vs = module_of(zv.spirv),
                       zero_fs = module_of(joined);
  const VkPipelineCache cache = empty_cache();
  Key zero_key = key;
  memset(zero_key.format, 0, sizeof zero_key.format);
  const Timed v = one(p.vs, plain_fs, p.v.inputs, key, cache);
  const Timed f = one(zero_vs, zero_fs, zv.inputs, zero_key, cache);
  const Timed joint = one(p.vs, p.fs, p.v.inputs, key, cache);
  say("vkgl: profile %u split: vertex+plain %.1f (v %.1f f %.1f) zero+fragment %.1f (v %.1f f "
      "%.1f) then both %.1f (v %.1f f %.1f, hits %d%d) same fragment SPIR-V %d",
      i, v.wall, v.vertex, v.fragment, f.wall, f.vertex, f.fragment, joint.wall, joint.vertex,
      joint.fragment, joint.hit_v, joint.hit_f, joined == p.joined);
  vk.vkDestroyPipelineCache(dev.device, cache, nullptr);
  for (const VkShaderModule m : {plain_fs, zero_vs, zero_fs})
    vk.vkDestroyShaderModule(dev.device, m, nullptr);
}

void threaded(const std::vector<Prepared>& all, const std::vector<const Key*>& keys) {
  for (uint32_t threads = 1; threads <= 4; ++threads) {
    std::atomic<size_t> next{0};
    std::atomic<uint64_t> busy_us{0};
    const auto work = [&] {
      for (size_t i; (i = next++) < all.size();) {
        const Prepared& p = all[i];
        busy_us += uint64_t(alone(p.vs, p.fs, p.v.inputs, *keys[i]).wall * 1e3);
      }
    };
    const double t0 = now_ms();
    std::vector<std::thread> others;
    for (uint32_t t = 1; t < threads; ++t) others.emplace_back(work);
    work();
    for (std::thread& t : others) t.join();
    say("vkgl: profile threads %u: %zu pipelines in %.0f ms, their own times %.0f ms", threads,
        all.size(), now_ms() - t0, double(busy_us.load()) / 1e3);
  }
}

}  // namespace

void profile_pipelines(const std::vector<ProfileJob>& jobs, unsigned what, uint32_t first,
                       uint32_t count) {
  say("vkgl: profile %u of %zu listed pipelines, from %u", what, jobs.size(), first);
  const VkPipelineCache shared = empty_cache();
  std::unordered_set<uint64_t> seen_v, seen_f;
  std::vector<Prepared> kept;
  std::vector<const Key*> keys;
  double sum[8] = {};
  uint32_t n = 0;
  for (uint32_t i = first; i < jobs.size() && i - first < count; ++i) {
    const ProfileJob& job = jobs[i];
    Prepared p;
    if (!prepare(job, &p)) {
      say("vkgl: profile %u does not compile", i);
      continue;
    }
    ++n;
    if (what & 1) {
      const Timed a = alone(p.vs, p.fs, p.v.inputs, job.key);
      const Timed again = alone(p.vs, p.fs, p.v.inputs, job.key);
      say("vkgl: profile %u cold: glsl %zu+%zu B spirv %zu+%zu B, to spirv %.1f+%.1f join %.2f "
          "modules %.2f, pipeline %.1f (feedback %.1f: v %.1f f %.1f) again %.1f",
          i, job.vertex->size(), job.fragment->size(), p.v.spirv.size() * 4, p.joined.size() * 4,
          p.vertex_ms, p.fragment_ms, p.join_ms, p.modules_ms, a.wall, a.all, a.vertex,
          a.fragment, again.wall);
      sum[0] += p.vertex_ms + p.fragment_ms + p.join_ms, sum[1] += p.modules_ms;
      sum[2] += a.wall, sum[3] += a.vertex, sum[4] += a.fragment, sum[5] += again.wall;
    }
    if (what & 2) {
      const Timed s = one(p.vs, p.fs, p.v.inputs, job.key, shared);
      const bool had_v = !seen_v.insert(fnv(job.vertex->data(), job.vertex->size())).second;
      const bool had_f = !seen_f.insert(fnv(job.fragment->data(), job.fragment->size())).second;
      say("vkgl: profile %u shared: seen %d%d hits %d%d%d pipeline %.1f (v %.1f f %.1f)", i, had_v,
          had_f, s.hit_v, s.hit_f, s.hit, s.wall, s.vertex, s.fragment);
    }
    if (what & 4) split(i, p, job.key);
    if (what & 8) {
      const VkPipelineCache cache = empty_cache();
      const Timed u = one(p.vs, p.fs, p.v.inputs, job.key, cache,
                          VK_PIPELINE_CREATE_DISABLE_OPTIMIZATION_BIT);
      const Timed o = one(p.vs, p.fs, p.v.inputs, job.key, cache);
      vk.vkDestroyPipelineCache(dev.device, cache, nullptr);
      say("vkgl: profile %u unoptimised: %.1f (v %.1f f %.1f) then optimised %.1f (hits %d%d%d)",
          i, u.wall, u.vertex, u.fragment, o.wall, o.hit_v, o.hit_f, o.hit);
      sum[6] += u.wall, sum[7] += o.wall;
    }
    if (what & 16) {
      kept.push_back(std::move(p));
      keys.push_back(&job.key);
    } else {
      release(p);
    }
  }
  if (what & 16) threaded(kept, keys);
  for (Prepared& p : kept) release(p);
  vk.vkDestroyPipelineCache(dev.device, shared, nullptr);
  say("vkgl: profile %u pipelines: to spirv %.0f ms, modules %.0f ms, pipelines cold %.0f ms "
      "(vertex %.0f, fragment %.0f), again %.0f ms, unoptimised %.0f ms then optimised %.0f ms",
      n, sum[0], sum[1], sum[2], sum[3], sum[4], sum[5], sum[6], sum[7]);
  say("vkgl: profile done");
}

}  // namespace vkgl
