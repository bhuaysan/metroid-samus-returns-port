// The Vulkan side of vkgl (vk.h).
#ifdef __ANDROID__
#include <android/log.h>
#endif

#include "../shared/blocked.h"
#include "pipelines.h"
#include "vk.h"

#include <dlfcn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <mutex>
#include <thread>

#include "trace.h"

namespace vkgl {

Functions vk;
Device dev;
Stats g_stats;

namespace {

char g_cache_path[1024] = "";
bool g_cache_read = true;
// How often the saving thread looks: an app that is killed keeps what was made before.
constexpr unsigned kSaveEverySeconds = 10;
uint64_t g_ids = 0;

uint64_t now_ns() {
  timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return uint64_t(t.tv_sec) * 1000000000u + uint64_t(t.tv_nsec);
}

}  // namespace

const Stats& stats() { return g_stats; }

void set_pipeline_cache(const char* path, bool read) {
  snprintf(g_cache_path, sizeof g_cache_path, "%s", path);
  g_cache_read = read;
}

namespace {
void (*g_stop_handler)(const char* line) = nullptr;
}
void set_stop_handler(void (*handler)(const char* line)) { g_stop_handler = handler; }

void say(const char* format, ...) {
  char line[2200];
  va_list args;
  va_start(args, format);
  vsnprintf(line, sizeof line, format, args);
  va_end(args);
  fprintf(stderr, "%s\n", line);
  fflush(stderr);
#ifdef __ANDROID__
  __android_log_print(ANDROID_LOG_INFO, "MSR", "%s", line);
#endif
}

void stop(const char* call, const char* format, ...) {
  char what[2048];
  va_list args;
  va_start(args, format);
  vsnprintf(what, sizeof what, format, args);
  va_end(args);
  fflush(stdout);
  char line[2200];
  snprintf(line, sizeof line, "vkgl: STOP %s %s", call, what);
  say("%s", line);
  if (g_stop_handler != nullptr) g_stop_handler(line);
  _exit(3);
}

void check(VkResult result, const char* call) {
  if (result < 0) stop(call, "failed with VkResult %d", int(result));
}

// --- the device ----------------------------------------------------------------------------------

namespace {

bool has_extension(const std::vector<VkExtensionProperties>& list, const char* name) {
  for (const auto& e : list)
    if (strcmp(e.extensionName, name) == 0) return true;
  return false;
}

void print_stats() {
  const Stats& s = g_stats;
  fprintf(stderr,
          "vkgl: draws %llu passes %llu submits %llu (%llu at the bound) pipelines %llu descriptor "
          "sets %llu\n"
          "vkgl: ring waits %llu (%.3f ms) finishes %llu uploads %llu (%llu bytes) uniform bytes "
          "%llu\n",
          (unsigned long long)s.draws, (unsigned long long)s.passes, (unsigned long long)s.submits,
          (unsigned long long)s.bound_submits, (unsigned long long)s.pipelines, (unsigned long long)s.descriptor_sets,
          (unsigned long long)s.ring_waits, double(s.ring_wait_ns) / 1e6,
          (unsigned long long)s.finishes, (unsigned long long)s.uploads,
          (unsigned long long)s.upload_bytes, (unsigned long long)s.uniform_bytes);
  if (dev.timestamps)
    fprintf(stderr, "vkgl: timed passes %llu GPU %.3f ms\n", (unsigned long long)s.timed_passes,
            double(s.pass_gpu_ns) / 1e6);
}

void at_exit() {
  if (dev.device == VK_NULL_HANDLE) return;
  stop_pipelines();
  finish();
  drain_presents();
  vk.vkDeviceWaitIdle(dev.device);  // the end of the process: the only one
  save_pipeline_cache();
  const char* env = getenv("VKGL_STATS");
  if (env != nullptr && env[0] == '1') print_stats();
}

void make_layouts() {
  VkDescriptorSetLayoutBinding b0[3] = {};
  for (uint32_t i = 0; i < 3; ++i) {
    b0[i].binding = i;
    b0[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    b0[i].descriptorCount = 1;
    b0[i].stageFlags = i == 1 ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
  }
  VkDescriptorSetLayoutBinding b1[4] = {};
  for (uint32_t i = 0; i < 4; ++i) {
    b1[i].binding = i;
    b1[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    b1[i].descriptorCount = 1;
    b1[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
  }
  VkDescriptorSetLayoutCreateInfo ci = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  ci.bindingCount = 3, ci.pBindings = b0;
  check(vk.vkCreateDescriptorSetLayout(dev.device, &ci, nullptr, &dev.set_layout[0]),
        "vkCreateDescriptorSetLayout");
  ci.bindingCount = 4, ci.pBindings = b1;
  check(vk.vkCreateDescriptorSetLayout(dev.device, &ci, nullptr, &dev.set_layout[1]),
        "vkCreateDescriptorSetLayout");
  VkPipelineLayoutCreateInfo pl = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  pl.setLayoutCount = 2, pl.pSetLayouts = dev.set_layout;
  check(vk.vkCreatePipelineLayout(dev.device, &pl, nullptr, &dev.layout), "vkCreatePipelineLayout");
}

void make_cache() {
  if (const char* threads = getenv("VKGL_DRAW_THREADS")) set_draw_threads(unsigned(atoi(threads)));
  const char* env = getenv("VKGL_PIPELINE_CACHE");
  if (env != nullptr && env[0] != '\0') set_pipeline_cache(env, true);
  std::vector<uint8_t> data;
  if (g_cache_path[0] != '\0' && g_cache_read) {
    if (FILE* f = fopen(g_cache_path, "rb")) {
      uint8_t part[65536];
      for (size_t n; (n = fread(part, 1, sizeof part, f)) > 0;)
        data.insert(data.end(), part, part + n);
      fclose(f);
    }
  }
  VkPipelineCacheCreateInfo ci = {VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
  // The driver checks the header itself and starts empty on a cache of another device.
  ci.initialDataSize = data.size(), ci.pInitialData = data.data();
  check(vk.vkCreatePipelineCache(dev.device, &ci, nullptr, &dev.cache), "vkCreatePipelineCache");
}

// The calls that may block, marked (runtime/shared/blocked.h, #302).
constexpr bool has(const char* text, const char* part) {
  for (; *text != '\0'; ++text) {
    int i = 0;
    while (part[i] != '\0' && text[i] == part[i]) ++i;
    if (part[i] == '\0') return true;
  }
  return false;
}

constexpr blocked::Cause cause_of(const char* call) {
  if (has(call, "vkCmd")) return blocked::kCmd;
  if (has(call, "QueueSubmit")) return blocked::kSubmit;
  if (has(call, "Fence")) return blocked::kFence;
  if (has(call, "Memory") && !has(call, "Requirements") && !has(call, "Bind"))
    return blocked::kMemory;
  if (has(call, "Descriptor")) return blocked::kDescriptor;
  if (has(call, "CommandBuffer") || has(call, "CommandPool")) return blocked::kCommandBuffer;
  if (has(call, "Create") || has(call, "Destroy")) return blocked::kCreate;
  return blocked::kOtherVk;
}

// One of Functions' pointers: the driver's function behind a mark.
template <class F>
struct Marked;
template <class R, class... A>
struct Marked<R(VKAPI_PTR*)(A...)> {
  template <auto Member, blocked::Cause C>
  struct Call {
    static inline R(VKAPI_PTR* real)(A...) = nullptr;
    static VKAPI_ATTR R VKAPI_CALL call(A... a) {
      const blocked::Scope mark(C);
      return real(a...);
    }
    static void put() {
      if (vk.*Member == nullptr || vk.*Member == &call) return;
      real = vk.*Member;
      vk.*Member = &call;
    }
  };
};

// Only when the marks are on: otherwise the driver's pointers stay as they are.
void mark_calls() {
  if (!blocked::on) return;
#define VKGL_MARK(name) Marked<PFN_##name>::Call<&Functions::name, cause_of(#name)>::put();
  VKGL_DEVICE_FUNCTIONS(VKGL_MARK)
  VKGL_XFB_FUNCTIONS(VKGL_MARK)
  VKGL_SWAPCHAIN_FUNCTIONS(VKGL_MARK)
#undef VKGL_MARK
}

bool open_once(const char** why) {
  void* lib = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
  if (lib == nullptr) lib = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
  *why = "no libvulkan";
  if (lib == nullptr) return false;
  const auto get =
      reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(lib, "vkGetInstanceProcAddr"));
  if (get == nullptr) return false;
  const auto create =
      reinterpret_cast<PFN_vkCreateInstance>(get(VK_NULL_HANDLE, "vkCreateInstance"));
  if (create == nullptr) return false;
  VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
  app.pApplicationName = "vkgl";
  app.apiVersion = VK_API_VERSION_1_3;
  VkInstanceCreateInfo ic = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
  ic.pApplicationInfo = &app;
#ifdef __ANDROID__
  const char* const window_extension = VK_KHR_ANDROID_SURFACE_EXTENSION_NAME;
#else
  const char* const window_extension = VK_EXT_HEADLESS_SURFACE_EXTENSION_NAME;
#endif
  const char* const surface_extensions[2] = {VK_KHR_SURFACE_EXTENSION_NAME, window_extension};
  const auto list = reinterpret_cast<PFN_vkEnumerateInstanceExtensionProperties>(
      get(VK_NULL_HANDLE, "vkEnumerateInstanceExtensionProperties"));
  uint32_t ni = 0;
  if (list != nullptr) list(nullptr, &ni, nullptr);
  std::vector<VkExtensionProperties> offered(ni);
  if (ni != 0) list(nullptr, &ni, offered.data());
  dev.surface = has_extension(offered, surface_extensions[0]) &&
                has_extension(offered, surface_extensions[1]);
  if (dev.surface) ic.enabledExtensionCount = 2, ic.ppEnabledExtensionNames = surface_extensions;
  *why = "vkCreateInstance failed (Vulkan 1.3)";
  if (create(&ic, nullptr, &dev.instance) != VK_SUCCESS) return false;
#define VKGL_LOAD(name) vk.name = reinterpret_cast<PFN_##name>(get(dev.instance, #name));
  VKGL_INSTANCE_FUNCTIONS(VKGL_LOAD)
  if (dev.surface) {
    VKGL_SURFACE_FUNCTIONS(VKGL_LOAD)
#ifdef __ANDROID__
    VKGL_LOAD(vkCreateAndroidSurfaceKHR)
#else
    VKGL_LOAD(vkCreateHeadlessSurfaceEXT)
#endif
  }
#undef VKGL_LOAD

  uint32_t n = 0;
  *why = "no Vulkan device";
  if (vk.vkEnumeratePhysicalDevices(dev.instance, &n, nullptr) < 0 || n == 0) return false;
  std::vector<VkPhysicalDevice> devices(n);
  if (vk.vkEnumeratePhysicalDevices(dev.instance, &n, devices.data()) < 0) return false;
  const char* want = getenv("VKGL_DEVICE");
  for (uint32_t i = 0; i < n && dev.physical == VK_NULL_HANDLE; ++i) {
    VkPhysicalDeviceProperties p;
    vk.vkGetPhysicalDeviceProperties(devices[i], &p);
    if (want == nullptr || want[0] == '\0' || strstr(p.deviceName, want) != nullptr)
      dev.physical = devices[i], dev.props = p;
  }
  *why = "no Vulkan device of the name in VKGL_DEVICE";
  if (dev.physical == VK_NULL_HANDLE) return false;
  *why = "the Vulkan device has no Vulkan 1.3";
  if (dev.props.apiVersion < VK_API_VERSION_1_3) return false;
  vk.vkGetPhysicalDeviceMemoryProperties(dev.physical, &dev.memory);

  uint32_t families = 0;
  vk.vkGetPhysicalDeviceQueueFamilyProperties(dev.physical, &families, nullptr);
  std::vector<VkQueueFamilyProperties> family(families);
  vk.vkGetPhysicalDeviceQueueFamilyProperties(dev.physical, &families, family.data());
  dev.family = families;
  for (uint32_t i = 0; i < families && dev.family == families; ++i)
    if (family[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) dev.family = i;
  *why = "no graphics queue";
  if (dev.family == families) return false;
  dev.timestamp_bits = family[dev.family].timestampValidBits;
  const char* ts = getenv("VKGL_TIMESTAMPS");
  dev.timestamps = ts != nullptr && ts[0] == '1' && dev.timestamp_bits != 0;

  uint32_t ne = 0;
  vk.vkEnumerateDeviceExtensionProperties(dev.physical, nullptr, &ne, nullptr);
  std::vector<VkExtensionProperties> ext(ne);
  vk.vkEnumerateDeviceExtensionProperties(dev.physical, nullptr, &ne, ext.data());

  VkPhysicalDeviceCustomBorderColorFeaturesEXT border = {
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT};
  VkPhysicalDeviceTransformFeedbackFeaturesEXT xfb = {
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TRANSFORM_FEEDBACK_FEATURES_EXT};
  VkPhysicalDeviceVulkan12Features f12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
  VkPhysicalDeviceVulkan13Features f13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
  VkPhysicalDeviceFeatures2 f2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
  f2.pNext = &f12, f12.pNext = &f13;
  void** tail = &f13.pNext;
  const bool has_border = has_extension(ext, VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME);
  const bool has_xfb = has_extension(ext, VK_EXT_TRANSFORM_FEEDBACK_EXTENSION_NAME);
  if (has_border) *tail = &border, tail = &border.pNext;
  if (has_xfb) *tail = &xfb, tail = &xfb.pNext;
  vk.vkGetPhysicalDeviceFeatures2(dev.physical, &f2);
  *why = "the device lacks dynamicRendering, synchronization2 or hostQueryReset";
  if (!f13.dynamicRendering || !f13.synchronization2 || !f12.hostQueryReset) return false;
  *why = "the device lacks independentBlend";
  if (!f2.features.independentBlend) return false;

  dev.custom_border = has_border && border.customBorderColors;
  dev.border_without_format = dev.custom_border && border.customBorderColorWithoutFormat;
  dev.transform_feedback = has_xfb && xfb.transformFeedback;
  dev.swapchain = dev.surface && has_extension(ext, VK_KHR_SWAPCHAIN_EXTENSION_NAME);
  dev.load_none = has_extension(ext, VK_EXT_LOAD_STORE_OP_NONE_EXTENSION_NAME);
  dev.display_timing =
      dev.swapchain && has_extension(ext, VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME);

  VkPhysicalDeviceCustomBorderColorFeaturesEXT on_border = {
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT};
  on_border.customBorderColors = VK_TRUE;
  on_border.customBorderColorWithoutFormat = border.customBorderColorWithoutFormat;
  VkPhysicalDeviceTransformFeedbackFeaturesEXT on_xfb = {
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TRANSFORM_FEEDBACK_FEATURES_EXT};
  on_xfb.transformFeedback = VK_TRUE;
  VkPhysicalDeviceVulkan12Features on12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
  on12.hostQueryReset = VK_TRUE;
  VkPhysicalDeviceVulkan13Features on13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
  on13.dynamicRendering = VK_TRUE, on13.synchronization2 = VK_TRUE;
  on13.shaderDemoteToHelperInvocation = f13.shaderDemoteToHelperInvocation;
  VkPhysicalDeviceFeatures2 on = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
  on.features.independentBlend = VK_TRUE;
  on.features.shaderClipDistance = f2.features.shaderClipDistance;
  on.pNext = &on12, on12.pNext = &on13;
  tail = &on13.pNext;
  std::vector<const char*> enabled;
  if (dev.custom_border) {
    enabled.push_back(VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME);
    *tail = &on_border, tail = &on_border.pNext;
  }
  if (dev.load_none) enabled.push_back(VK_EXT_LOAD_STORE_OP_NONE_EXTENSION_NAME);
  if (dev.swapchain) enabled.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
  if (dev.display_timing) enabled.push_back(VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME);
  if (dev.transform_feedback) {
    enabled.push_back(VK_EXT_TRANSFORM_FEEDBACK_EXTENSION_NAME);
    *tail = &on_xfb, tail = &on_xfb.pNext;
  }

  const float priority[2] = {1.0f, 1.0f};
  const uint32_t queues = family[dev.family].queueCount > 1 ? 2 : 1;
  VkDeviceQueueCreateInfo qc = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
  qc.queueFamilyIndex = dev.family, qc.queueCount = queues, qc.pQueuePriorities = priority;
  VkDeviceCreateInfo dc = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
  dc.pNext = &on;
  dc.queueCreateInfoCount = 1, dc.pQueueCreateInfos = &qc;
  dc.enabledExtensionCount = uint32_t(enabled.size()), dc.ppEnabledExtensionNames = enabled.data();
  *why = "vkCreateDevice failed";
  if (vk.vkCreateDevice(dev.physical, &dc, nullptr, &dev.device) != VK_SUCCESS) return false;
#define VKGL_LOAD(name)                                                              \
  vk.name = reinterpret_cast<PFN_##name>(vk.vkGetDeviceProcAddr(dev.device, #name)); \
  *why = "the device lacks " #name;                                                  \
  if (vk.name == nullptr) return false;
  VKGL_DEVICE_FUNCTIONS(VKGL_LOAD)
  if (dev.transform_feedback) {
    VKGL_XFB_FUNCTIONS(VKGL_LOAD)
  }
  if (dev.swapchain) {
    VKGL_SWAPCHAIN_FUNCTIONS(VKGL_LOAD)
  }
  if (dev.display_timing) {
    VKGL_TIMING_FUNCTIONS(VKGL_LOAD)
  }
#undef VKGL_LOAD
  mark_calls();
  vk.vkGetDeviceQueue(dev.device, dev.family, 0, &dev.queue);
  vk.vkGetDeviceQueue(dev.device, dev.family, queues - 1, &dev.present);
  make_layouts();
  make_cache();
  // One barrier submitted and waited for before at_exit() is registered: a layer's statics that
  // the first barrier and the first wait construct are then destroyed after at_exit() has run, not
  // before (the validation layer's synchronisation check crashed there).
  VkMemoryBarrier2 barrier = {VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
  barrier.srcStageMask = barrier.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
  VkDependencyInfo dependency = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
  dependency.memoryBarrierCount = 1, dependency.pMemoryBarriers = &barrier;
  vk.vkCmdPipelineBarrier2(cmd(), &dependency);
  finish();
  g_stats = Stats();
  atexit(at_exit);
  if (g_cache_path[0] != '\0' || has_pipeline_list())
    std::thread([] {
      for (;;) {
        sleep(kSaveEverySeconds);
        save_pipeline_cache();
      }
    }).detach();
  return true;
}

}  // namespace

bool open_device(const char** why) {
  static std::mutex mu;
  static const char* reason = "";
  static int state = 0;  // 1 open, -1 failed
  std::lock_guard<std::mutex> lock(mu);
  if (state == 0) state = open_once(&reason) ? 1 : -1;
  *why = reason;
  return state == 1;
}

namespace {
std::atomic<uint64_t> g_made_all{0};
std::mutex g_save_mu;
uint64_t g_saved = 0;  // g_made_all when the file was last written; under g_save_mu
}  // namespace

void count_pipeline() { g_made_all.fetch_add(1); }

void save_pipeline_cache() {
  save_pipeline_list();
  if (g_cache_path[0] == '\0' || dev.cache == VK_NULL_HANDLE) return;
  std::lock_guard<std::mutex> lock(g_save_mu);
  const uint64_t made = g_made_all.load();
  if (made == g_saved) return;
  size_t size = 0;
  if (vk.vkGetPipelineCacheData(dev.device, dev.cache, &size, nullptr) != VK_SUCCESS || size == 0)
    return;
  std::vector<uint8_t> data(size);
  // VK_INCOMPLETE where the cache grew between the two: what is there is taken.
  if (vk.vkGetPipelineCacheData(dev.device, dev.cache, &size, data.data()) < 0) return;
  char part[1040];
  snprintf(part, sizeof part, "%s.part", g_cache_path);
  FILE* f = fopen(part, "wb");
  if (f == nullptr) return;
  const bool ok = fwrite(data.data(), 1, size, f) == size;
  if (fclose(f) == 0 && ok && rename(part, g_cache_path) == 0) g_saved = made;
  else remove(part);
}

// --- memory --------------------------------------------------------------------------------------

namespace {

// Blocks of one memory type, linear and optimal resources apart (bufferImageGranularity), each
// with its free ranges in order of offset. A large allocation has a block of its own.
constexpr VkDeviceSize kBlock = 32u << 20;
struct Range {
  VkDeviceSize offset, size;
};
struct MemBlock {
  VkDeviceMemory memory;
  VkDeviceSize size;
  uint8_t* mapped;
  uint32_t type;
  bool image, own;
  std::vector<Range> free;
};
std::vector<MemBlock*> g_blocks;

uint32_t memory_type(uint32_t bits, Mem kind) {
  const VkMemoryPropertyFlags device = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
  const VkMemoryPropertyFlags host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
  const VkMemoryPropertyFlags coherent = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
  const VkMemoryPropertyFlags cached = VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
  VkMemoryPropertyFlags want[3];
  if (kind == Mem::kDevice) want[0] = device, want[1] = 0, want[2] = 0;
  else if (kind == Mem::kUpload)
    want[0] = host | coherent | device, want[1] = host | coherent, want[2] = host | coherent;
  else want[0] = host | cached, want[1] = host | coherent, want[2] = host | coherent;
  for (int w = 0; w < 3; ++w)
    for (uint32_t i = 0; i < dev.memory.memoryTypeCount; ++i) {
      const VkMemoryPropertyFlags has = dev.memory.memoryTypes[i].propertyFlags;
      if ((bits >> i & 1) && (has & want[w]) == want[w] &&
          !(has & VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT))
        return i;
    }
  stop("vkAllocateMemory", "no memory type for bits 0x%x", bits);
}

bool take(MemBlock* b, VkDeviceSize size, VkDeviceSize align, VkDeviceSize* at) {
  for (size_t i = 0; i < b->free.size(); ++i) {
    const Range r = b->free[i];
    const VkDeviceSize start = (r.offset + align - 1) / align * align;
    if (start + size > r.offset + r.size) continue;
    const Range before = {r.offset, start - r.offset};
    const Range after = {start + size, r.offset + r.size - start - size};
    b->free.erase(b->free.begin() + long(i));
    if (after.size != 0) b->free.insert(b->free.begin() + long(i), after);
    if (before.size != 0) b->free.insert(b->free.begin() + long(i), before);
    *at = start;
    return true;
  }
  return false;
}

}  // namespace

Alloc allocate(const VkMemoryRequirements& need, Mem kind, bool image) {
  const uint32_t type = memory_type(need.memoryTypeBits, kind);
  // Atom-sized and atom-aligned, so that a mapped range can be invalidated alone.
  const VkDeviceSize atom = dev.props.limits.nonCoherentAtomSize;
  const VkDeviceSize align = need.alignment > atom ? need.alignment : atom;
  const VkDeviceSize size = (need.size + atom - 1) / atom * atom;
  const bool own = size >= kBlock / 4;
  MemBlock* block = nullptr;
  VkDeviceSize at = 0;
  if (!own)
    for (MemBlock* b : g_blocks)
      if (b->type == type && b->image == image && !b->own && take(b, size, align, &at)) {
        block = b;
        break;
      }
  if (block == nullptr) {
    block = new MemBlock{VK_NULL_HANDLE, own ? size : kBlock, nullptr, type, image, own, {}};
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = block->size, ai.memoryTypeIndex = type;
    check(vk.vkAllocateMemory(dev.device, &ai, nullptr, &block->memory), "vkAllocateMemory");
    if (dev.memory.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) {
      void* p = nullptr;
      check(vk.vkMapMemory(dev.device, block->memory, 0, VK_WHOLE_SIZE, 0, &p), "vkMapMemory");
      block->mapped = static_cast<uint8_t*>(p);
    }
    block->free.push_back({0, block->size});
    g_blocks.push_back(block);
    take(block, size, align, &at);
  }
  return {block->memory, at, size, block->mapped != nullptr ? block->mapped + at : nullptr, block};
}

void release(const Alloc& a) {
  MemBlock* b = static_cast<MemBlock*>(a.block);
  if (b == nullptr) return;
  if (b->own) {
    for (size_t i = 0; i < g_blocks.size(); ++i)
      if (g_blocks[i] == b) {
        g_blocks.erase(g_blocks.begin() + long(i));
        break;
      }
    vk.vkFreeMemory(dev.device, b->memory, nullptr);
    delete b;
    return;
  }
  size_t i = 0;
  while (i < b->free.size() && b->free[i].offset < a.offset) ++i;
  b->free.insert(b->free.begin() + long(i), Range{a.offset, a.size});
  if (i + 1 < b->free.size() && a.offset + a.size == b->free[i + 1].offset) {
    b->free[i].size += b->free[i + 1].size;
    b->free.erase(b->free.begin() + long(i) + 1);
  }
  if (i > 0 && b->free[i - 1].offset + b->free[i - 1].size == b->free[i].offset) {
    b->free[i - 1].size += b->free[i].size;
    b->free.erase(b->free.begin() + long(i));
  }
}

Buf make_buffer(VkDeviceSize size, VkBufferUsageFlags usage, Mem kind) {
  Buf b;
  b.size = size;
  b.id = ++g_ids;
  VkBufferCreateInfo ci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  ci.size = size, ci.usage = usage, ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  check(vk.vkCreateBuffer(dev.device, &ci, nullptr, &b.handle), "vkCreateBuffer");
  VkMemoryRequirements need;
  vk.vkGetBufferMemoryRequirements(dev.device, b.handle, &need);
  b.mem = allocate(need, kind, false);
  check(vk.vkBindBufferMemory(dev.device, b.handle, b.mem.memory, b.mem.offset),
        "vkBindBufferMemory");
  return b;
}

void destroy_buffer(Buf* b) {
  if (b->handle == VK_NULL_HANDLE) return;
  vk.vkDestroyBuffer(dev.device, b->handle, nullptr);
  release(b->mem);
  *b = Buf();
}

// --- images --------------------------------------------------------------------------------------

bool is_depth(VkFormat f) { return f == VK_FORMAT_D24_UNORM_S8_UINT; }
VkImageAspectFlags aspects(VkFormat f) {
  return is_depth(f) ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT
                     : VK_IMAGE_ASPECT_COLOR_BIT;
}

namespace {

VkImageView make_view(const Image& im, VkImageAspectFlags aspect, uint32_t levels,
                      uint32_t first = 0) {
  VkImageViewCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  ci.image = im.handle, ci.viewType = VK_IMAGE_VIEW_TYPE_2D, ci.format = im.format;
  ci.subresourceRange = {aspect, first, levels, 0, 1};
  VkImageView v;
  check(vk.vkCreateImageView(dev.device, &ci, nullptr, &v), "vkCreateImageView");
  return v;
}

}  // namespace

Image* make_image(VkFormat format, uint32_t width, uint32_t height, uint32_t levels) {
  Image* im = new Image;
  im->format = format, im->width = width, im->height = height, im->levels = levels;
  im->id = ++g_ids;
  VkFormatProperties fp;
  vk.vkGetPhysicalDeviceFormatProperties(dev.physical, format, &fp);
  const VkFormatFeatureFlags attachment = is_depth(format)
                                              ? VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT
                                              : VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT;
  if (!(fp.optimalTilingFeatures & attachment) ||
      !(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT))
    stop("vkCreateImage", "the device cannot attach and sample format %d", int(format));
  VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  ci.imageType = VK_IMAGE_TYPE_2D, ci.format = format;
  ci.extent = {width, height, 1};
  ci.mipLevels = levels, ci.arrayLayers = 1, ci.samples = VK_SAMPLE_COUNT_1_BIT;
  ci.tiling = VK_IMAGE_TILING_OPTIMAL;
  ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
             VK_IMAGE_USAGE_TRANSFER_DST_BIT |
             (is_depth(format) ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
                               : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
  ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE, ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  check(vk.vkCreateImage(dev.device, &ci, nullptr, &im->handle), "vkCreateImage");
  VkMemoryRequirements need;
  vk.vkGetImageMemoryRequirements(dev.device, im->handle, &need);
  im->mem = allocate(need, Mem::kDevice, true);
  check(vk.vkBindImageMemory(dev.device, im->handle, im->mem.memory, im->mem.offset),
        "vkBindImageMemory");
  im->attach = make_view(*im, aspects(format), 1);
  if (is_depth(format)) {
    im->sample = make_view(*im, VK_IMAGE_ASPECT_DEPTH_BIT, levels);
    im->stencil = make_view(*im, VK_IMAGE_ASPECT_STENCIL_BIT, levels);
  } else {
    im->sample = make_view(*im, VK_IMAGE_ASPECT_COLOR_BIT, levels);
  }
  return im;
}

VkImageView level_view(Image* im, uint32_t level) {
  if (level == 0) return im->attach;
  if (im->mips.size() < level) im->mips.resize(level, VK_NULL_HANDLE);
  VkImageView& v = im->mips[level - 1];
  if (v == VK_NULL_HANDLE) v = make_view(*im, aspects(im->format), 1, level);
  return v;
}

void transition(VkCommandBuffer cmd_buffer, Image* im, VkImageLayout layout,
                VkPipelineStageFlags2 stage, VkAccessFlags2 access, bool write) {
  const bool change = im->layout != layout;
  if (trace::on) {
    if (layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) trace::use(im, "then sampled");
    else if (layout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL) trace::use(im, "then copied");
    else if (layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) trace::use(im, "then copied over");
    else if (layout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR) trace::use(im, "then presented");
  }
  VkPipelineStageFlags2 src_stage;
  VkAccessFlags2 src_access = im->write_access;
  if (write || change) {
    src_stage = im->write_stage | im->read_stages;
  } else {
    if ((stage & ~im->read_stages) == 0) return;
    src_stage = im->write_stage;
  }
  if (change || src_stage != 0) {
    VkImageMemoryBarrier2 b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.srcStageMask = src_stage, b.srcAccessMask = src_access;
    b.dstStageMask = stage, b.dstAccessMask = access;
    b.oldLayout = im->layout, b.newLayout = layout;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = im->handle;
    b.subresourceRange = {aspects(im->format), 0, VK_REMAINING_MIP_LEVELS, 0, 1};
    VkDependencyInfo dep = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dep.imageMemoryBarrierCount = 1, dep.pImageMemoryBarriers = &b;
    vk.vkCmdPipelineBarrier2(cmd_buffer, &dep);
  }
  im->layout = layout;
  if (write) {
    const VkAccessFlags2 writes = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT |
                                  VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                                  VK_ACCESS_2_TRANSFER_WRITE_BIT;
    im->write_stage = stage, im->write_access = access & writes, im->read_stages = 0;
  } else if (change) {
    // The change of layout is a write that `stage` already waits for.
    im->write_stage = stage, im->write_access = 0, im->read_stages = stage;
  } else {
    im->read_stages |= stage;
  }
}

// --- the ring of submissions ---------------------------------------------------------------------

namespace {

enum class Kind : uint8_t { kBuffer, kImage, kView, kSampler, kPipeline, kShader, kSet };
struct Garbage {
  Kind kind;
  uint64_t handle;
  uint64_t handle2;
  Alloc mem;
};

constexpr VkDeviceSize kStageChunk = 4u << 20, kUniformChunkBytes = 1u << 20;
constexpr uint32_t kQueries = 256, kStamps = 512;

struct QueryUse {
  uint64_t* result;
  uint32_t* open;
};

struct Slot {
  VkCommandPool pool;
  VkCommandBuffer main, pre, tail;  // tail: what waits for a swapchain image
  // The buffers of `main`'s and `tail`'s parts in their order (more than one with late draws),
  // the one being recorded, and those made for them, reused with the pool.
  std::vector<VkCommandBuffer> body, after, more;
  size_t more_at;
  VkCommandBuffer at, on;  // on: where to go on after the late draw being recorded
  VkCommandBuffer parked;  // the other pass's (vk.h, park_buffer)
  std::vector<std::pair<VkCommandBuffer, LateDraw>> late;
  VkFence fence;
  uint64_t serial;  // the submission it holds or ran last
  bool submitted;   // the fence is pending or signalled and not yet retired
  std::vector<Garbage> garbage;
  std::vector<Buf> stage;
  size_t stage_at;
  VkDeviceSize stage_used;
  std::vector<UniformChunk*> uniform;
  size_t uniform_at;
  VkQueryPool occlusion, stamps;
  std::vector<QueryUse> queries;
  uint32_t nstamps;
};

Slot g_slot[kSlots];
uint32_t g_at = 0;
uint64_t g_serial = 0, g_completed = 0, g_epoch = 1;
bool g_open = false, g_pre = false, g_tail = false;
uint64_t g_draws_at_submit = 0;  // g_stats.draws at the last submit()
std::vector<VkSemaphore> g_waits;  // of the tail
std::mutex g_queue_mu;

void destroy(const Garbage& g) {
  switch (g.kind) {
    case Kind::kBuffer: vk.vkDestroyBuffer(dev.device, VkBuffer(g.handle), nullptr); break;
    case Kind::kImage: vk.vkDestroyImage(dev.device, VkImage(g.handle), nullptr); break;
    case Kind::kView: vk.vkDestroyImageView(dev.device, VkImageView(g.handle), nullptr); break;
    case Kind::kSampler: vk.vkDestroySampler(dev.device, VkSampler(g.handle), nullptr); break;
    case Kind::kPipeline: vk.vkDestroyPipeline(dev.device, VkPipeline(g.handle), nullptr); break;
    case Kind::kShader: vk.vkDestroyShaderModule(dev.device, VkShaderModule(g.handle), nullptr); break;
    case Kind::kSet: {
      VkDescriptorSet s = VkDescriptorSet(g.handle);
      vk.vkFreeDescriptorSets(dev.device, VkDescriptorPool(g.handle2), 1, &s);
      break;
    }
  }
  release(g.mem);
}

// The slot's submission has run: its results are taken and its garbage goes.
void retire(Slot& s) {
  if (!s.submitted) return;
  if (s.serial > g_completed) g_completed = s.serial;
  for (size_t i = 0; i < s.queries.size(); ++i) {
    uint64_t samples = 0;
    check(vk.vkGetQueryPoolResults(dev.device, s.occlusion, uint32_t(i), 1, sizeof samples,
                                   &samples, sizeof samples,
                                   VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT),
          "vkGetQueryPoolResults");
    *s.queries[i].result |= samples;
    --*s.queries[i].open;
  }
  s.queries.clear();
  for (uint32_t i = 0; i + 1 < s.nstamps; i += 2) {
    uint64_t t[2] = {};
    if (vk.vkGetQueryPoolResults(dev.device, s.stamps, i, 2, sizeof t, t, sizeof t[0],
                                 VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT) != VK_SUCCESS)
      continue;
    ++g_stats.timed_passes;
    g_stats.pass_gpu_ns +=
        uint64_t(double(t[1] - t[0]) * double(dev.props.limits.timestampPeriod));
  }
  s.nstamps = 0;
  for (const Garbage& g : s.garbage) destroy(g);
  s.garbage.clear();
  s.submitted = false;
}

void make_slot(Slot& s) {
  VkCommandPoolCreateInfo pc = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  pc.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, pc.queueFamilyIndex = dev.family;
  check(vk.vkCreateCommandPool(dev.device, &pc, nullptr, &s.pool), "vkCreateCommandPool");
  VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
  ai.commandPool = s.pool, ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, ai.commandBufferCount = 1;
  check(vk.vkAllocateCommandBuffers(dev.device, &ai, &s.main), "vkAllocateCommandBuffers");
  check(vk.vkAllocateCommandBuffers(dev.device, &ai, &s.pre), "vkAllocateCommandBuffers");
  check(vk.vkAllocateCommandBuffers(dev.device, &ai, &s.tail), "vkAllocateCommandBuffers");
  VkFenceCreateInfo fc = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
  check(vk.vkCreateFence(dev.device, &fc, nullptr, &s.fence), "vkCreateFence");
  VkQueryPoolCreateInfo qc = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
  qc.queryType = VK_QUERY_TYPE_OCCLUSION, qc.queryCount = kQueries;
  check(vk.vkCreateQueryPool(dev.device, &qc, nullptr, &s.occlusion), "vkCreateQueryPool");
  if (dev.timestamps) {
    qc.queryType = VK_QUERY_TYPE_TIMESTAMP, qc.queryCount = kStamps;
    check(vk.vkCreateQueryPool(dev.device, &qc, nullptr, &s.stamps), "vkCreateQueryPool");
  }
}

void begin(VkCommandBuffer c) {
  VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  check(vk.vkBeginCommandBuffer(c, &bi), "vkBeginCommandBuffer");
}

void wait_fence(Slot& s) {
  check(vk.vkWaitForFences(dev.device, 1, &s.fence, VK_TRUE, UINT64_MAX), "vkWaitForFences");
}

// The slot of the open submission, opened when nothing is.
Slot& open() {
  Slot& s = g_slot[g_at];
  if (g_open) return s;
  if (s.pool == VK_NULL_HANDLE) make_slot(s);
  if (s.submitted) {
    if (vk.vkGetFenceStatus(dev.device, s.fence) != VK_SUCCESS) {
      const uint64_t t0 = now_ns();
      wait_fence(s);
      ++g_stats.ring_waits;
      g_stats.ring_wait_ns += now_ns() - t0;
    }
    retire(s);
  }
  s.stage_at = 0, s.stage_used = 0, s.uniform_at = 0;
  s.body.assign(1, s.main), s.after.clear(), s.late.clear();
  s.more_at = 0, s.at = s.main, s.parked = VK_NULL_HANDLE;
  for (UniformChunk* c : s.uniform) c->used = 0;
  ++g_epoch;
  check(vk.vkResetFences(dev.device, 1, &s.fence), "vkResetFences");
  check(vk.vkResetCommandPool(dev.device, s.pool, 0), "vkResetCommandPool");
  begin(s.main);
  s.serial = ++g_serial;
  g_open = true, g_pre = false, g_tail = false;
  forget_bound();
  return s;
}

// A further command buffer of the slot's pool, begun.
VkCommandBuffer further(Slot& s) {
  if (s.more_at == s.more.size()) {
    VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool = s.pool, ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, ai.commandBufferCount = 1;
    VkCommandBuffer c;
    check(vk.vkAllocateCommandBuffers(dev.device, &ai, &c), "vkAllocateCommandBuffers");
    s.more.push_back(c);
  }
  const VkCommandBuffer c = s.more[s.more_at++];
  begin(c);
  return c;
}

// What is left of the late draws, then every buffer of the submission is ended.
void record_late(Slot& s) {
  for (const auto& l : s.late) {
    const VkCommandBuffer c = l.first;
    const LateDraw& d = l.second;
    vk.vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_wait(d.job));
    if (d.indexed)
      vk.vkCmdDrawIndexed(c, d.count, d.instances, 0, 0, 0);
    else
      vk.vkCmdDraw(c, d.count, d.instances, d.first, 0);
    vk.vkCmdEndRendering(c);
  }
  s.late.clear();
}

void drop(Kind kind, uint64_t handle, const Alloc& mem = Alloc(), uint64_t handle2 = 0) {
  // To the open submission: it runs after every earlier one.
  open().garbage.push_back({kind, handle, handle2, mem});
}

}  // namespace

uint64_t serial() { return open().serial; }
VkCommandBuffer cmd() { return open().at; }

void late_begin() {
  Slot& s = open();
  const VkCommandBuffer own = further(s);
  s.on = further(s);
  std::vector<VkCommandBuffer>& list = g_tail ? s.after : s.body;
  list.push_back(own), list.push_back(s.on);
  s.at = own;
  forget_bound();
}

void late_end(const LateDraw& draw) {
  Slot& s = g_slot[g_at];
  s.late.emplace_back(s.at, draw);
  s.at = s.on;
  forget_bound();
}

bool late_pending() { return g_open && !g_slot[g_at].late.empty(); }
uint64_t open_draws() { return g_stats.draws - g_draws_at_submit; }

void park_buffer() {
  Slot& s = open();
  const VkCommandBuffer c = further(s);
  (g_tail ? s.after : s.body).push_back(c);
  s.parked = s.at, s.at = c;
  forget_bound();
}

void swap_buffers() {
  Slot& s = g_slot[g_at];
  std::swap(s.at, s.parked);
  forget_bound();
}

void join_buffers() {
  Slot& s = g_slot[g_at];
  const VkCommandBuffer c = further(s);
  (g_tail ? s.after : s.body).push_back(c);
  s.at = c, s.parked = VK_NULL_HANDLE;
  forget_bound();
}

VkCommandBuffer pre_cmd() {
  Slot& s = open();
  if (!g_pre) begin(s.pre), g_pre = true;
  return s.pre;
}

namespace {
constexpr uint32_t kTimePairs = 64;
VkQueryPool g_times = VK_NULL_HANDLE;
uint32_t g_time_at = 0;
}  // namespace

uint32_t time_begin() {
  if (g_times == VK_NULL_HANDLE) {
    VkQueryPoolCreateInfo qc = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    qc.queryType = VK_QUERY_TYPE_TIMESTAMP, qc.queryCount = 2 * kTimePairs;
    check(vk.vkCreateQueryPool(dev.device, &qc, nullptr, &g_times), "vkCreateQueryPool");
  }
  const uint32_t pair = g_time_at;
  g_time_at = (g_time_at + 1) % kTimePairs;
  end_pass();  // a tiler runs a pass as a whole: the times lie between passes
  const VkCommandBuffer c = cmd();
  vk.vkResetQueryPool(dev.device, g_times, 2 * pair, 2);
  vk.vkCmdWriteTimestamp2(c, VK_PIPELINE_STAGE_2_NONE, g_times, 2 * pair);
  return pair;
}

void time_end(uint32_t pair) {
  end_pass();
  vk.vkCmdWriteTimestamp2(cmd(), VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, g_times, 2 * pair + 1);
}

uint64_t time_result(uint32_t pair) {
  uint64_t t[2] = {};
  check(vk.vkGetQueryPoolResults(dev.device, g_times, 2 * pair, 2, sizeof t, t, sizeof t[0],
                                 VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT),
        "vkGetQueryPoolResults");
  const uint64_t mask = dev.timestamp_bits >= 64 ? ~0ull : (1ull << dev.timestamp_bits) - 1;
  return uint64_t(double((t[1] - t[0]) & mask) * double(dev.props.limits.timestampPeriod));
}

std::mutex& queue_mutex() { return g_queue_mu; }
std::mutex& present_mutex() {
  static std::mutex second;
  return dev.present == dev.queue ? g_queue_mu : second;
}

void submit_after(VkSemaphore wait) {
  Slot& s = open();
  if (!g_tail) {
    end_pass();
    begin(s.tail);
    s.after.assign(1, s.tail), s.at = s.tail;
    g_tail = true;
    forget_bound();
  }
  g_waits.push_back(wait);
}

void submit(VkSemaphore signal) {
  if (!g_open && signal == VK_NULL_HANDLE) return;
  open();
  end_pass();
  Slot& s = g_slot[g_at];
  record_late(s);
  static std::vector<VkCommandBufferSubmitInfo> buffers;  // the drawing thread's
  buffers.clear();
  const auto add = [](VkCommandBuffer c) {
    check(vk.vkEndCommandBuffer(c), "vkEndCommandBuffer");
    VkCommandBufferSubmitInfo info = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
    info.commandBuffer = c;
    buffers.push_back(info);
  };
  if (g_pre) add(s.pre);
  for (const VkCommandBuffer c : s.body) add(c);
  const uint32_t n = uint32_t(buffers.size());
  for (const VkCommandBuffer c : s.after) add(c);
  // Two batches when a part waits for a swapchain image, so that the rest does not.
  VkSubmitInfo2 si[2] = {{VK_STRUCTURE_TYPE_SUBMIT_INFO_2}, {VK_STRUCTURE_TYPE_SUBMIT_INFO_2}};
  si[0].commandBufferInfoCount = n, si[0].pCommandBufferInfos = buffers.data();
  uint32_t batches = 1;
  VkSemaphoreSubmitInfo waits[4] = {}, done = {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
  if (g_tail) {
    si[1].commandBufferInfoCount = uint32_t(buffers.size()) - n;
    si[1].pCommandBufferInfos = buffers.data() + n;
    if (g_waits.size() > 4) stop("glDraw", "into more than four window images at once");
    for (size_t i = 0; i < g_waits.size(); ++i) {
      waits[i] = {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
      waits[i].semaphore = g_waits[i];
      waits[i].stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    }
    si[1].waitSemaphoreInfoCount = uint32_t(g_waits.size()), si[1].pWaitSemaphoreInfos = waits;
    batches = 2;
  }
  if (signal != VK_NULL_HANDLE) {
    done.semaphore = signal, done.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    si[batches - 1].signalSemaphoreInfoCount = 1, si[batches - 1].pSignalSemaphoreInfos = &done;
  }
  {
    std::unique_lock<std::mutex> lock(g_queue_mu, std::defer_lock);
    {
      const blocked::Scope mark(blocked::kSubmitLock);
      lock.lock();
    }
    check(vk.vkQueueSubmit2(dev.queue, batches, si, s.fence), "vkQueueSubmit2");
  }
  g_waits.clear();
  ++g_stats.submits;
  g_draws_at_submit = g_stats.draws;
  s.submitted = true;
  g_open = false, g_tail = false;
  g_at = (g_at + 1) % kSlots;
}

bool serial_done(uint64_t s) {
  if (s <= g_completed) return true;
  for (Slot& slot : g_slot)
    if (slot.submitted && slot.serial == s)
      return vk.vkGetFenceStatus(dev.device, slot.fence) == VK_SUCCESS;
  return false;
}

void wait_serial(uint64_t s) {
  if (s <= g_completed) return;
  if (g_open && g_slot[g_at].serial == s) submit();
  // Every submission up to `s`, oldest first, so that each is retired in order.
  for (uint32_t i = 0; i < kSlots; ++i) {
    Slot& slot = g_slot[(g_at + i) % kSlots];
    if (slot.submitted && slot.serial <= s && !(g_open && &slot == &g_slot[g_at])) {
      wait_fence(slot);
      retire(slot);
    }
  }
}

void finish() {
  if (g_serial == 0) return;
  submit();
  wait_serial(g_serial);
  ++g_stats.finishes;
}

Span stage(VkDeviceSize bytes, VkDeviceSize align) {
  Slot& s = open();
  while (true) {
    if (s.stage_at < s.stage.size()) {
      const Buf& b = s.stage[s.stage_at];
      const VkDeviceSize at = (s.stage_used + align - 1) / align * align;
      if (at + bytes <= b.size) {
        s.stage_used = at + bytes;
        return {b.handle, at, b.mem.mapped + at};
      }
      ++s.stage_at, s.stage_used = 0;
      continue;
    }
    s.stage.push_back(make_buffer(
        bytes > kStageChunk ? bytes : kStageChunk,
        VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, Mem::kUpload));
  }
}

UniformChunk* uniform_chunk(VkDeviceSize need) {
  Slot& s = open();
  while (true) {
    if (s.uniform_at < s.uniform.size()) {
      UniformChunk* c = s.uniform[s.uniform_at];
      if (c->used + need <= kUniformChunkBytes) return c;
      ++s.uniform_at, ++g_epoch;
      continue;
    }
    UniformChunk* c = new UniformChunk;
    c->buf = make_buffer(kUniformChunkBytes + kUniformRange, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                         Mem::kUpload);
    c->used = 0;
    s.uniform.push_back(c);
  }
}

uint64_t uniform_epoch() { return g_epoch; }

VkDescriptorSet make_set(VkDescriptorSetLayout layout, VkDescriptorPool* pool) {
  static std::vector<VkDescriptorPool> pools;
  VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  ai.descriptorSetCount = 1, ai.pSetLayouts = &layout;
  VkDescriptorSet set;
  for (size_t i = pools.size(); i-- > 0;) {
    ai.descriptorPool = pools[i];
    if (vk.vkAllocateDescriptorSets(dev.device, &ai, &set) == VK_SUCCESS) {
      *pool = pools[i];
      ++g_stats.descriptor_sets;
      return set;
    }
  }
  const VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 3 * 256},
                                         {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4 * 256}};
  VkDescriptorPoolCreateInfo ci = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  ci.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
  ci.maxSets = 256, ci.poolSizeCount = 2, ci.pPoolSizes = sizes;
  VkDescriptorPool made;
  check(vk.vkCreateDescriptorPool(dev.device, &ci, nullptr, &made), "vkCreateDescriptorPool");
  pools.push_back(made);
  ai.descriptorPool = made;
  check(vk.vkAllocateDescriptorSets(dev.device, &ai, &set), "vkAllocateDescriptorSets");
  *pool = made;
  ++g_stats.descriptor_sets;
  return set;
}

void drop_set(VkDescriptorSet set, VkDescriptorPool pool) {
  drop(Kind::kSet, uint64_t(set), Alloc(), uint64_t(pool));
}
void drop_buffer(Buf* b) {
  if (b->handle == VK_NULL_HANDLE) return;
  drop(Kind::kBuffer, uint64_t(b->handle), b->mem);
  *b = Buf();
}
void drop_view(VkImageView v) {
  if (v != VK_NULL_HANDLE) drop(Kind::kView, uint64_t(v));
}
void drop_sampler(VkSampler s) { drop(Kind::kSampler, uint64_t(s)); }
void drop_pipeline(VkPipeline p) { drop(Kind::kPipeline, uint64_t(p)); }
void drop_shader(VkShaderModule m) { drop(Kind::kShader, uint64_t(m)); }

void drop_image(Image* im) {
  if (im == nullptr) return;
  drop_view(im->attach);
  drop_view(im->sample);
  drop_view(im->stencil);
  for (const VkImageView v : im->mips) drop_view(v);
  drop(Kind::kImage, uint64_t(im->handle), im->mem);
  delete im;
}

QuerySlot occlusion_query(uint64_t* result, uint32_t* open_count) {
  Slot& s = open();
  if (s.queries.size() == kQueries) stop("glBeginQuery", "more than %u queries a submission", kQueries);
  const uint32_t index = uint32_t(s.queries.size());
  s.queries.push_back({result, open_count});
  ++*open_count;
  vk.vkResetQueryPool(dev.device, s.occlusion, index, 1);
  return {s.occlusion, index};
}

void timestamp_begin() {
  if (!dev.timestamps) return;
  Slot& s = open();
  if (s.nstamps + 2 > kStamps) return;
  vk.vkResetQueryPool(dev.device, s.stamps, s.nstamps, 2);
  vk.vkCmdWriteTimestamp2(s.main, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, s.stamps, s.nstamps);
}

void timestamp_end() {
  if (!dev.timestamps) return;
  Slot& s = open();
  if (s.nstamps + 2 > kStamps) return;
  vk.vkCmdWriteTimestamp2(s.main, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, s.stamps, s.nstamps + 1);
  s.nstamps += 2;
}

}  // namespace vkgl
