// The pipelines by content, the list of them and the threads that make the listed ones before
// play (pipelines.h). The list holds each stage's GLSL and the key, so that it is good after a
// change of the translator to SPIR-V, of the driver or of the pipeline cache: the threads
// compile the text as this build does. It is written through <file>.part and a rename, and read
// only when its checksum, version and device fit and every field is in its range.
#include <errno.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "pipelines.h"

namespace vkgl {
namespace {

constexpr char kMagic[8] = {'V', 'K', 'G', 'L', 'P', 'I', 'P', 'E'};
constexpr uint32_t kVersion = 1;
// The bounds a file is read within and written to.
constexpr uint32_t kMaxEntries = 1024, kMaxSources = 2048, kMaxSource = 256u << 10;
constexpr size_t kMaxFile = 16u << 20;
// A listed pipeline no draw took in this many runs that wrote the list is left out.
constexpr uint32_t kMaxAge = 64;

struct Source {
  std::string text;
  uint64_t hash;
  std::once_flag once;  // of `module`, by the threads that make pipelines ahead
  Module module;
  bool compiled = false;
};

enum class State : uint8_t { kIdle, kMaking, kReady };

struct Entry {
  PipelineId id;
  Source* vertex = nullptr;  // null: not listed (a capturing pipeline, or no GLSL)
  Source* fragment = nullptr;
  uint32_t age = 0;  // runs since a draw took it
  bool from_file = false, used = false;
  State state = State::kIdle;
  VkPipeline pipeline = VK_NULL_HANDLE;
  PipelineJob* job = nullptr;  // while kMaking for a draw recorded before it
};

}  // namespace

struct PipelineJob {
  PipelineId id;
  VkShaderModule vertex, fragment;
  std::vector<Variable> inputs;
  std::string vertex_glsl, fragment_glsl;
  VkPipeline pipeline = VK_NULL_HANDLE;
  bool started = false, done = false;
};

namespace {

struct IdBytes {
  size_t operator()(const PipelineId& k) const { return size_t(fnv(&k, sizeof k)); }
  bool operator()(const PipelineId& a, const PipelineId& b) const {
    return memcmp(&a, &b, sizeof a) == 0;
  }
};

struct Store {
  std::mutex mu;
  std::condition_variable changed;
  std::unordered_map<PipelineId, std::unique_ptr<Entry>, IdBytes, IdBytes> entries;
  std::map<uint64_t, std::unique_ptr<Source>> sources;
  char path[1024] = "";
  bool read = true, loaded = false, dirty = false;
  // The threads.
  std::vector<std::thread> threads;
  std::vector<Entry*> jobs;  // the file's entries, the most recently used first
  size_t next = 0;
  uint32_t running = 0;
  bool started = false, quit = false;
  PipelinesAhead ahead = {};
  uint64_t started_ns = 0;
  PipelineTimes times = {};
  // The draws' own (pipeline_later): the jobs stay, as the pipelines do.
  std::vector<std::unique_ptr<PipelineJob>> late;
  std::vector<std::thread> late_threads;
  std::condition_variable late_given;
  size_t late_next = 0;
  unsigned draw_threads = 3;
  uint64_t made_here = 0;  // pipelines a draw made itself
  unsigned profile = 0;
  uint32_t profile_first = 0, profile_count = 0;
};
Store& store() {
  // Never destroyed: a thread may still look at it while the process ends.
  static Store* s = new Store;
  return *s;
}

uint64_t now_ns() {
  timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return uint64_t(t.tv_sec) * 1000000000u + uint64_t(t.tv_nsec);
}

Source* source_of(Store& s, const std::string& text) {
  const uint64_t hash = fnv(text.data(), text.size());
  std::unique_ptr<Source>& at = s.sources[hash];
  if (!at) {
    at = std::make_unique<Source>();
    at->text = text, at->hash = hash;
  }
  return at.get();
}

// --- the file ------------------------------------------------------------------------------------

struct Head {
  char magic[8];
  uint32_t version, vendor, device, key_bytes, sources, entries;
};
static_assert(sizeof(Head) == 32);

bool format_has(uint32_t format, VkFormatFeatureFlags want, bool buffer) {
  // The core formats end here; a value past them may not be asked about.
  if (format == 0 || format > uint32_t(VK_FORMAT_ASTC_12x12_SRGB_BLOCK)) return false;
  VkFormatProperties p;
  vk.vkGetPhysicalDeviceFormatProperties(dev.physical, VkFormat(format), &p);
  return ((buffer ? p.bufferFeatures : p.optimalTilingFeatures) & want) == want;
}

bool key_in_range(const Key& k) {
  if (k.colours > kPipelineColours || k.capture != 0 || k.blend_on >= 1u << kPipelineColours ||
      (k.topology != VK_PRIMITIVE_TOPOLOGY_POINT_LIST &&
       k.topology != VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST))
    return false;
  for (int f = 0; f < 4; ++f)
    if ((k.blend >> (4 * f) & 15) > VK_BLEND_FACTOR_SRC_ALPHA_SATURATE) return false;
  if ((k.blend >> 16 & 7) > VK_BLEND_OP_MAX || (k.blend >> 19 & 7) > VK_BLEND_OP_MAX ||
      k.blend >> 22 != 0)
    return false;
  for (const uint8_t f : k.format)
    if (f != 0 && !format_has(f, VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT, true)) return false;
  for (uint32_t i = 0; i < kPipelineColours; ++i)
    if (k.colour[i] != 0 &&
        (i >= k.colours ||
         !format_has(k.colour[i], VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT, false)))
      return false;
  return k.depth == 0 ||
         format_has(k.depth, VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT, false);
}

struct Row {
  uint32_t vertex, fragment, age;
  Key key;
};
static_assert(sizeof(Row) == 40);

// The bytes of a list, whole, or why they are not one.
const char* parse(const std::vector<uint8_t>& data, std::vector<std::string>* texts,
                  std::vector<Row>* rows) {
  Head h;
  if (data.size() < sizeof h + 8) return "it is too short";
  memcpy(&h, data.data(), sizeof h);
  if (memcmp(h.magic, kMagic, 8) != 0) return "it is not a pipeline list";
  if (h.version != kVersion || h.key_bytes != sizeof(Key)) return "it is of another version";
  const size_t end = data.size() - 8;
  uint64_t sum;
  memcpy(&sum, data.data() + end, 8);
  if (sum != fnv(data.data(), end)) return "its checksum is wrong";
  if (h.vendor != dev.props.vendorID || h.device != dev.props.deviceID)
    return "it is of another device";
  if (h.sources > kMaxSources || h.entries > kMaxEntries) return "it holds too much";
  size_t at = sizeof h;
  for (uint32_t i = 0; i < h.sources; ++i) {
    uint32_t n;
    if (end - at < 4) return "it is cut short";
    memcpy(&n, data.data() + at, 4);
    at += 4;
    if (n == 0 || n > kMaxSource || end - at < n) return "a shader's length is wrong";
    if (memchr(data.data() + at, 0, n) != nullptr) return "a shader holds a zero byte";
    texts->emplace_back(reinterpret_cast<const char*>(data.data() + at), n);
    at += n;
  }
  if (end - at != size_t(h.entries) * sizeof(Row)) return "it is cut short";
  rows->resize(h.entries);
  memcpy(rows->data(), data.data() + at, end - at);
  for (const Row& r : *rows)
    if (r.vertex >= h.sources || r.fragment >= h.sources || !key_in_range(r.key))
      return "an entry is out of range";
  return nullptr;
}

// Under s.mu, with the device open.
void load(Store& s) {
  if (s.loaded) return;
  s.loaded = true;
  const char* env = getenv("VKGL_PIPELINE_LIST");
  if (env != nullptr && env[0] != '\0') snprintf(s.path, sizeof s.path, "%s", env);
  if (s.path[0] == '\0' || !s.read) return;
  FILE* f = fopen(s.path, "rb");
  if (f == nullptr) return;
  std::vector<uint8_t> data;
  uint8_t part[65536];
  for (size_t n; data.size() <= kMaxFile && (n = fread(part, 1, sizeof part, f)) > 0;)
    data.insert(data.end(), part, part + n);
  fclose(f);
  std::vector<std::string> texts;
  std::vector<Row> rows;
  const char* why = data.size() > kMaxFile ? "it is too long" : parse(data, &texts, &rows);
  if (why != nullptr) {
    say("vkgl: the pipeline list %s is ignored: %s", s.path, why);
    return;
  }
  std::vector<Source*> sources;
  for (const std::string& t : texts) sources.push_back(source_of(s, t));
  std::stable_sort(rows.begin(), rows.end(),
                   [](const Row& a, const Row& b) { return a.age < b.age; });
  for (const Row& r : rows) {
    PipelineId id = {sources[r.vertex]->hash, sources[r.fragment]->hash, r.key};
    std::unique_ptr<Entry>& at = s.entries[id];
    if (at) continue;
    at = std::make_unique<Entry>();
    at->id = id;
    at->vertex = sources[r.vertex], at->fragment = sources[r.fragment];
    at->age = std::min(r.age, kMaxAge) + 1;
    at->from_file = true;
    s.jobs.push_back(at.get());
  }
}

template <class T>
void put(std::vector<uint8_t>* out, const T& v) {
  const uint8_t* p = reinterpret_cast<const uint8_t*>(&v);
  out->insert(out->end(), p, p + sizeof v);
}

// Under s.mu.
std::vector<uint8_t> serialise(Store& s) {
  std::vector<const Entry*> list;
  for (const auto& e : s.entries)
    if (e.second->vertex != nullptr && (e.second->used || e.second->from_file) &&
        e.second->age <= kMaxAge)
      list.push_back(e.second.get());
  std::sort(list.begin(), list.end(), [](const Entry* a, const Entry* b) {
    if (a->age != b->age) return a->age < b->age;
    return memcmp(&a->id, &b->id, sizeof a->id) < 0;
  });
  std::vector<const Source*> sources;
  std::unordered_map<const Source*, uint32_t> at;
  std::vector<Row> rows;
  size_t bytes = sizeof(Head) + 8;
  for (const Entry* e : list) {
    if (rows.size() == kMaxEntries) break;
    size_t more = sizeof(Row);
    uint32_t added = 0;
    for (const Source* src : {e->vertex, e->fragment})
      if (!at.count(src)) more += 4 + src->text.size(), ++added;
    if (bytes + more > kMaxFile || sources.size() + added > kMaxSources ||
        e->vertex->text.size() > kMaxSource || e->fragment->text.size() > kMaxSource)
      continue;
    bytes += more;
    Row r = {0, 0, e->age, e->id.key};
    uint32_t* index[2] = {&r.vertex, &r.fragment};
    const Source* src[2] = {e->vertex, e->fragment};
    for (int i = 0; i < 2; ++i) {
      const auto found = at.emplace(src[i], uint32_t(sources.size()));
      if (found.second) sources.push_back(src[i]);
      *index[i] = found.first->second;
    }
    rows.push_back(r);
  }
  std::vector<uint8_t> out;
  out.reserve(bytes);
  Head h = {{}, kVersion, dev.props.vendorID, dev.props.deviceID, uint32_t(sizeof(Key)),
            uint32_t(sources.size()), uint32_t(rows.size())};
  memcpy(h.magic, kMagic, 8);
  put(&out, h);
  for (const Source* src : sources) {
    put(&out, uint32_t(src->text.size()));
    out.insert(out.end(), src->text.begin(), src->text.end());
  }
  for (const Row& r : rows) put(&out, r);
  put(&out, fnv(out.data(), out.size()));
  return out;
}

// --- the threads ---------------------------------------------------------------------------------

VkShaderModule module_of(const std::vector<uint32_t>& spirv) {
  VkShaderModuleCreateInfo ci = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  ci.codeSize = spirv.size() * 4, ci.pCode = spirv.data();
  VkShaderModule m = VK_NULL_HANDLE;
  if (vk.vkCreateShaderModule(dev.device, &ci, nullptr, &m) != VK_SUCCESS) return VK_NULL_HANDLE;
  return m;
}

void compile_once(Source* src, Stage stage) {
  std::call_once(src->once, [&] {
    std::string log;
    src->compiled = compile(stage, src->text.c_str(), &src->module, &log);
  });
}

// The pipeline of a listed entry from its GLSL, or VK_NULL_HANDLE: a draw then makes it.
VkPipeline make_listed(const Entry& e) {
  compile_once(e.vertex, Stage::kVertex);
  compile_once(e.fragment, Stage::kFragment);
  const Module& v = e.vertex->module;
  const Module& f = e.fragment->module;
  if (!e.vertex->compiled || !e.fragment->compiled || v.stage != Stage::kVertex ||
      f.stage != Stage::kFragment)
    return VK_NULL_HANDLE;
  if (v.inputs.size() > kPipelineAttribs) return VK_NULL_HANDLE;
  for (uint32_t i = 0; i < kPipelineAttribs; ++i)
    if ((e.id.key.format[i] != 0) != (i < v.inputs.size())) return VK_NULL_HANDLE;
  std::vector<uint32_t> joined;
  std::string log;
  if (!join(v, f, &joined, &log)) return VK_NULL_HANDLE;
  const VkShaderModule vs = module_of(v.spirv), fs = module_of(joined);
  VkPipeline p = VK_NULL_HANDLE;
  VkResult result = VK_SUCCESS;
  if (vs != VK_NULL_HANDLE && fs != VK_NULL_HANDLE)
    p = make_pipeline(vs, fs, v.inputs, e.id.key, &result);
  if (vs != VK_NULL_HANDLE) vk.vkDestroyShaderModule(dev.device, vs, nullptr);
  if (fs != VK_NULL_HANDLE) vk.vkDestroyShaderModule(dev.device, fs, nullptr);
  return p;
}

// The next entry of the list, when there is one. `lock` holds s.mu.
bool make_next(Store& s, std::unique_lock<std::mutex>& lock) {
  if (s.quit || s.next >= s.jobs.size()) return false;
  Entry* e = s.jobs[s.next++];
  if (e->state != State::kIdle) return true;  // a draw was faster
  e->state = State::kMaking;
  lock.unlock();
  const uint64_t t0 = now_ns();
  const VkPipeline p = make_listed(*e);
  const uint64_t ns = now_ns() - t0;
  lock.lock();
  e->pipeline = p;
  e->state = p != VK_NULL_HANDLE ? State::kReady : State::kIdle;
  if (p != VK_NULL_HANDLE) ++s.ahead.made;
  else ++s.ahead.failed;
  s.ahead.longest_ns = std::max(s.ahead.longest_ns, ns);
  s.changed.notify_all();
  return true;
}

// What a draw or its job made. Under s.mu.
void made(Store& s, Entry* e, VkPipeline pipeline, uint64_t ns, const std::string& vertex,
          const std::string& fragment) {
  e->pipeline = pipeline, e->state = State::kReady;
  e->job = nullptr;
  ++s.times.made;
  s.times.all_ns += ns;
  s.times.longest_ns = std::max(s.times.longest_ns, ns);
  if (e->from_file) ++s.times.listed;
  if (e->vertex == nullptr && !e->id.key.capture && !vertex.empty() && !fragment.empty()) {
    e->vertex = source_of(s, vertex), e->fragment = source_of(s, fragment);
    s.dirty = true;
  }
  s.changed.notify_all();
}

// Makes `job`'s pipeline on this thread. `lock` holds s.mu and the job is not started.
void run_job(Store& s, PipelineJob& job, std::unique_lock<std::mutex>& lock) {
  job.started = true;
  lock.unlock();
  const uint64_t t0 = now_ns();
  VkResult result = VK_SUCCESS;
  const VkPipeline p = make_pipeline(job.vertex, job.fragment, job.inputs, job.id.key, &result);
  check(result, "vkCreateGraphicsPipelines");
  const uint64_t ns = now_ns() - t0;
  lock.lock();
  job.pipeline = p, job.done = true;
  made(s, s.entries[job.id].get(), p, ns, job.vertex_glsl, job.fragment_glsl);
  job.vertex_glsl = std::string(), job.fragment_glsl = std::string();
}

// The drawing thread may be held to one core (app/jni/app.cpp, run_cores): a thread it starts
// inherits that, and here they would take their turns on it.
void any_core() {
  cpu_set_t all;
  CPU_ZERO(&all);
  for (int c = 0; c < CPU_SETSIZE; ++c) CPU_SET(c, &all);
  if (sched_setaffinity(0, sizeof all, &all) != 0)
    say("vkgl: a pipeline thread stays on its starter's cores: %s", strerror(errno));
}

void work_late() {
  any_core();
  Store& s = store();
  std::unique_lock<std::mutex> lock(s.mu);
  while (true) {
    s.late_given.wait(lock, [&] { return s.quit || s.late_next < s.late.size(); });
    if (s.quit) return;
    PipelineJob& job = *s.late[s.late_next++];
    if (!job.started) run_job(s, job, lock);
  }
}

void work() {
  Store& s = store();
  std::unique_lock<std::mutex> lock(s.mu);
  while (make_next(s, lock)) {
  }
  if (--s.running == 0) s.ahead.ns = now_ns() - s.started_ns;
  s.changed.notify_all();
}

}  // namespace

void set_pipeline_list(const char* path, bool read) {
  Store& s = store();
  std::lock_guard<std::mutex> lock(s.mu);
  snprintf(s.path, sizeof s.path, "%s", path);
  s.read = read;
}

void set_pipeline_profile(unsigned what, uint32_t first, uint32_t count) {
  Store& s = store();
  std::lock_guard<std::mutex> lock(s.mu);
  s.profile = what, s.profile_first = first, s.profile_count = count;
}

bool has_pipeline_list() {
  Store& s = store();
  std::lock_guard<std::mutex> lock(s.mu);
  const char* env = getenv("VKGL_PIPELINE_LIST");
  return s.path[0] != '\0' || (env != nullptr && env[0] != '\0');
}

void start_pipelines(unsigned threads) {
  if (dev.device == VK_NULL_HANDLE) return;
  Store& s = store();
  std::unique_lock<std::mutex> lock(s.mu);
  if (s.started || s.quit) return;
  s.started = true;
  s.started_ns = now_ns();
  load(s);
  s.ahead.listed = uint32_t(s.jobs.size());
  if (const char* env = getenv("VKGL_PIPELINE_PROFILE")) {
    s.profile_count = 1024;
    sscanf(env, "%u,%u,%u", &s.profile, &s.profile_first, &s.profile_count);
  }
  if (s.profile != 0) {
    std::vector<ProfileJob> jobs;
    for (const Entry* e : s.jobs)
      jobs.push_back({&e->vertex->text, &e->fragment->text, e->id.key});
    // In the file's order whatever the ages: two runs profile the same entries.
    std::sort(jobs.begin(), jobs.end(), [](const ProfileJob& a, const ProfileJob& b) {
      const uint64_t x[2] = {fnv(a.vertex->data(), a.vertex->size()),
                             fnv(a.fragment->data(), a.fragment->size())};
      const uint64_t y[2] = {fnv(b.vertex->data(), b.vertex->size()),
                             fnv(b.fragment->data(), b.fragment->size())};
      if (x[0] != y[0]) return x[0] < y[0];
      if (x[1] != y[1]) return x[1] < y[1];
      return memcmp(&a.key, &b.key, sizeof a.key) < 0;
    });
    s.jobs.clear();  // none is made ahead: the draws make their own
    lock.unlock();
    profile_pipelines(jobs, s.profile, s.profile_first, s.profile_count);
    return;
  }
  // The first one here, and only then the handler that ends the threads at exit: what a driver
  // or a layer constructs at the first pipeline is destroyed after the threads have ended, not
  // under them.
  s.running = 1;
  make_next(s, lock);
  s.running = 0;
  const size_t left = s.jobs.size() - std::min(s.next, s.jobs.size());
  if (left == 0 || s.quit) {
    s.ahead.ns = now_ns() - s.started_ns;
    return;
  }
  atexit(stop_pipelines);
  if (threads == 0) threads = 1;
  if (threads > left) threads = unsigned(left);
  s.running = threads;
  for (unsigned i = 0; i < threads; ++i) s.threads.emplace_back(work);
}

bool wait_pipelines(unsigned ms) {
  Store& s = store();
  std::unique_lock<std::mutex> lock(s.mu);
  return s.changed.wait_for(lock, std::chrono::milliseconds(ms), [&] { return s.running == 0; });
}

void stop_pipelines() {
  Store& s = store();
  std::vector<std::thread> threads;
  {
    std::lock_guard<std::mutex> lock(s.mu);
    s.quit = true;
    threads.swap(s.threads);
    for (std::thread& t : s.late_threads) threads.push_back(std::move(t));
    s.late_threads.clear();
  }
  store().late_given.notify_all();
  for (std::thread& t : threads) t.join();
  // What draws still wait for is made here: this may be an atexit handler that runs while what a
  // driver constructed at the first pipeline is still there, the last submit's does not.
  std::unique_lock<std::mutex> lock(s.mu);
  for (size_t i = 0; i < s.late.size(); ++i)
    if (!s.late[i]->started) run_job(s, *s.late[i], lock);
}

PipelinesAhead pipelines_ahead() {
  Store& s = store();
  std::lock_guard<std::mutex> lock(s.mu);
  return s.ahead;
}

PipelineTimes take_pipeline_times() {
  Store& s = store();
  std::lock_guard<std::mutex> lock(s.mu);
  const PipelineTimes t = s.times;
  s.times = PipelineTimes();
  return t;
}

bool pipeline_take(const PipelineId& id, VkPipeline* out, PipelineJob** later) {
  *later = nullptr;
  Store& s = store();
  std::unique_lock<std::mutex> lock(s.mu);
  load(s);
  std::unique_ptr<Entry>& at = s.entries[id];
  if (!at) {
    at = std::make_unique<Entry>();
    at->id = id;
  }
  Entry* e = at.get();
  if (e->state == State::kMaking && e->job != nullptr) {
    *later = e->job;
    return false;
  }
  if (e->state == State::kMaking) {
    const uint64_t t0 = now_ns();
    s.changed.wait(lock, [&] { return e->state != State::kMaking; });
    const uint64_t ns = now_ns() - t0;
    ++s.times.waits;
    s.times.wait_ns += ns;
    s.times.longest_wait_ns = std::max(s.times.longest_wait_ns, ns);
  }
  if (!e->used) {
    e->used = true, e->age = 0;
    if (e->vertex != nullptr) s.dirty = true;
  }
  if (e->state == State::kReady) {
    *out = e->pipeline;
    return true;
  }
  e->state = State::kMaking;
  return false;
}

void pipeline_made(const PipelineId& id, VkPipeline pipeline, uint64_t ns,
                   const std::string& vertex, const std::string& fragment) {
  Store& s = store();
  std::lock_guard<std::mutex> lock(s.mu);
  ++s.made_here;
  made(s, s.entries[id].get(), pipeline, ns, vertex, fragment);
}

void set_draw_threads(unsigned threads) {
  Store& s = store();
  std::lock_guard<std::mutex> lock(s.mu);
  s.draw_threads = threads;
}

bool pipeline_may_wait() {
  Store& s = store();
  std::lock_guard<std::mutex> lock(s.mu);
  return s.draw_threads != 0 && !s.quit && (s.made_here != 0 || s.ahead.made != 0);
}

PipelineJob* pipeline_later(const PipelineId& id, VkShaderModule vertex, VkShaderModule fragment,
                            const std::vector<Variable>& inputs, const std::string& vertex_glsl,
                            const std::string& fragment_glsl) {
  Store& s = store();
  std::lock_guard<std::mutex> lock(s.mu);
  if (s.late_threads.empty()) {
    atexit(stop_pipelines);
    for (unsigned i = 0; i < s.draw_threads; ++i) s.late_threads.emplace_back(work_late);
  }
  s.late.push_back(std::make_unique<PipelineJob>(
      PipelineJob{id, vertex, fragment, inputs, vertex_glsl, fragment_glsl}));
  s.entries[id]->job = s.late.back().get();
  s.late_given.notify_one();
  return s.late.back().get();
}

VkPipeline pipeline_wait(PipelineJob* job) {
  Store& s = store();
  std::unique_lock<std::mutex> lock(s.mu);
  if (job->done) return job->pipeline;
  const uint64_t t0 = now_ns();
  // This thread takes its share: the job waited for first, then whatever none has started.
  while (!job->done) {
    PipelineJob* next = !job->started ? job : nullptr;
    for (size_t i = s.late_next; next == nullptr && i < s.late.size(); ++i)
      if (!s.late[i]->started) next = s.late[i].get();
    if (next != nullptr) run_job(s, *next, lock);
    else s.changed.wait(lock, [&] { return job->done; });
  }
  const uint64_t ns = now_ns() - t0;
  ++s.times.held;
  s.times.held_ns += ns;
  s.times.longest_held_ns = std::max(s.times.longest_held_ns, ns);
  return job->pipeline;
}

void save_pipeline_list() {
  static std::mutex writing;
  std::lock_guard<std::mutex> one(writing);
  Store& s = store();
  std::vector<uint8_t> data;
  char path[1024];
  {
    std::lock_guard<std::mutex> lock(s.mu);
    if (s.path[0] == '\0' || !s.dirty) return;
    data = serialise(s);
    s.dirty = false;
    memcpy(path, s.path, sizeof path);
  }
  char part[1040];
  snprintf(part, sizeof part, "%s.part", path);
  FILE* f = fopen(part, "wb");
  bool ok = f != nullptr;
  if (ok) {
    ok = fwrite(data.data(), 1, data.size(), f) == data.size();
    ok = fclose(f) == 0 && ok && rename(part, path) == 0;
  }
  if (!ok) {
    remove(part);
    std::lock_guard<std::mutex> lock(s.mu);
    s.dirty = true;
  }
}

}  // namespace vkgl
