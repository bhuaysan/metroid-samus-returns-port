// libvulkan by dlopen, the instance and the device, memory, images with their tracked layouts and
// the ring of submissions (docs/vulkan.md). One device per process; everything here is used by one
// thread at a time (the thread that draws).
#pragma once

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#if defined(__ANDROID__) && !defined(VK_USE_PLATFORM_ANDROID_KHR)
#define VK_USE_PLATFORM_ANDROID_KHR
#endif
#include <vulkan/vulkan.h>

#include <stddef.h>
#include <stdint.h>

#include <mutex>
#include <vector>

#include "vkgl.h"

namespace vkgl {

#define VKGL_INSTANCE_FUNCTIONS(X)              \
  X(vkEnumeratePhysicalDevices)                 \
  X(vkGetPhysicalDeviceProperties)              \
  X(vkGetPhysicalDeviceFeatures2)               \
  X(vkGetPhysicalDeviceMemoryProperties)        \
  X(vkGetPhysicalDeviceQueueFamilyProperties)   \
  X(vkGetPhysicalDeviceFormatProperties)        \
  X(vkEnumerateDeviceExtensionProperties)       \
  X(vkCreateDevice)                             \
  X(vkGetDeviceProcAddr)

#define VKGL_DEVICE_FUNCTIONS(X)     \
  X(vkGetDeviceQueue)                \
  X(vkDeviceWaitIdle)                \
  X(vkQueueSubmit2)                  \
  X(vkCreateFence)                   \
  X(vkResetFences)                   \
  X(vkWaitForFences)                 \
  X(vkGetFenceStatus)                \
  X(vkCreateCommandPool)             \
  X(vkResetCommandPool)              \
  X(vkAllocateCommandBuffers)        \
  X(vkBeginCommandBuffer)            \
  X(vkEndCommandBuffer)              \
  X(vkAllocateMemory)                \
  X(vkFreeMemory)                    \
  X(vkMapMemory)                     \
  X(vkInvalidateMappedMemoryRanges)  \
  X(vkCreateBuffer)                  \
  X(vkDestroyBuffer)                 \
  X(vkGetBufferMemoryRequirements)   \
  X(vkBindBufferMemory)              \
  X(vkCreateImage)                   \
  X(vkDestroyImage)                  \
  X(vkGetImageMemoryRequirements)    \
  X(vkBindImageMemory)               \
  X(vkCreateImageView)               \
  X(vkDestroyImageView)              \
  X(vkCreateSampler)                 \
  X(vkDestroySampler)                \
  X(vkCreateShaderModule)            \
  X(vkDestroyShaderModule)           \
  X(vkCreateDescriptorSetLayout)     \
  X(vkCreatePipelineLayout)          \
  X(vkCreateDescriptorPool)          \
  X(vkAllocateDescriptorSets)        \
  X(vkFreeDescriptorSets)            \
  X(vkUpdateDescriptorSets)          \
  X(vkCreatePipelineCache)           \
  X(vkDestroyPipelineCache)          \
  X(vkGetPipelineCacheData)          \
  X(vkCreateGraphicsPipelines)       \
  X(vkDestroyPipeline)               \
  X(vkCreateQueryPool)               \
  X(vkResetQueryPool)                \
  X(vkGetQueryPoolResults)           \
  X(vkCmdBeginRendering)             \
  X(vkCmdEndRendering)               \
  X(vkCmdPipelineBarrier2)           \
  X(vkCmdBindPipeline)               \
  X(vkCmdBindDescriptorSets)         \
  X(vkCmdBindVertexBuffers2)         \
  X(vkCmdBindIndexBuffer)            \
  X(vkCmdSetViewport)                \
  X(vkCmdSetScissor)                 \
  X(vkCmdSetCullMode)                \
  X(vkCmdSetFrontFace)               \
  X(vkCmdSetDepthTestEnable)         \
  X(vkCmdSetDepthWriteEnable)        \
  X(vkCmdSetDepthCompareOp)          \
  X(vkCmdSetStencilTestEnable)       \
  X(vkCmdSetStencilOp)               \
  X(vkCmdSetStencilCompareMask)      \
  X(vkCmdSetStencilWriteMask)        \
  X(vkCmdSetStencilReference)        \
  X(vkCmdSetPrimitiveTopology)       \
  X(vkCmdSetBlendConstants)          \
  X(vkCmdSetRasterizerDiscardEnable) \
  X(vkCmdDraw)                       \
  X(vkCmdDrawIndexed)                \
  X(vkCmdClearAttachments)           \
  X(vkCmdCopyImage)                  \
  X(vkCmdCopyBufferToImage)          \
  X(vkCmdCopyImageToBuffer)          \
  X(vkCmdBeginQuery)                 \
  X(vkCmdEndQuery)                   \
  X(vkCmdWriteTimestamp2)            \
  X(vkQueueWaitIdle)                 \
  X(vkCreateSemaphore)               \
  X(vkDestroySemaphore)

// Window surfaces: absent where the instance or the device has no swapchain (window.cpp asks).
#define VKGL_SURFACE_FUNCTIONS(X)                \
  X(vkDestroySurfaceKHR)                         \
  X(vkGetPhysicalDeviceSurfaceSupportKHR)        \
  X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR)   \
  X(vkGetPhysicalDeviceSurfaceFormatsKHR)        \
  X(vkGetPhysicalDeviceSurfacePresentModesKHR)
#define VKGL_SWAPCHAIN_FUNCTIONS(X) \
  X(vkCreateSwapchainKHR)           \
  X(vkDestroySwapchainKHR)          \
  X(vkGetSwapchainImagesKHR)        \
  X(vkAcquireNextImageKHR)          \
  X(vkQueuePresentKHR)
// Only with VK_GOOGLE_display_timing.
#define VKGL_TIMING_FUNCTIONS(X)     \
  X(vkGetPastPresentationTimingGOOGLE) \
  X(vkGetRefreshCycleDurationGOOGLE)

// Only with VK_EXT_transform_feedback.
#define VKGL_XFB_FUNCTIONS(X)            \
  X(vkCmdBindTransformFeedbackBuffersEXT) \
  X(vkCmdBeginTransformFeedbackEXT)       \
  X(vkCmdEndTransformFeedbackEXT)

struct Functions {
#define VKGL_MEMBER(name) PFN_##name name;
  VKGL_INSTANCE_FUNCTIONS(VKGL_MEMBER)
  VKGL_DEVICE_FUNCTIONS(VKGL_MEMBER)
  VKGL_XFB_FUNCTIONS(VKGL_MEMBER)
  VKGL_SURFACE_FUNCTIONS(VKGL_MEMBER)
  VKGL_SWAPCHAIN_FUNCTIONS(VKGL_MEMBER)
  VKGL_TIMING_FUNCTIONS(VKGL_MEMBER)
#ifdef __ANDROID__
  PFN_vkCreateAndroidSurfaceKHR vkCreateAndroidSurfaceKHR;
#else
  PFN_vkCreateHeadlessSurfaceEXT vkCreateHeadlessSurfaceEXT;
#endif
#undef VKGL_MEMBER
};
extern Functions vk;

struct Device {
  VkInstance instance;
  VkPhysicalDevice physical;
  VkDevice device;
  VkQueue queue;
  VkQueue present;  // the family's second queue where it has one, else `queue`
  uint32_t family;
  VkPhysicalDeviceProperties props;
  VkPhysicalDeviceMemoryProperties memory;
  bool custom_border, border_without_format, transform_feedback;
  bool surface, swapchain, display_timing;  // window surfaces (window.cpp)
  bool load_none;  // VK_EXT_load_store_op_none: an attachment a pass neither loads nor stores
  VkPipelineCache cache;
  VkDescriptorSetLayout set_layout[2];
  VkPipelineLayout layout;
  uint32_t timestamp_bits;
  bool timestamps;  // VKGL_TIMESTAMPS=1
};
extern Device dev;

// Opens libvulkan and the device once. False with *why when there is none.
bool open_device(const char** why);
void check(VkResult result, const char* call);

extern Stats g_stats;

// --- memory and buffers -------------------------------------------------------------------------

enum class Mem : uint8_t { kDevice, kUpload, kReadback };

struct Alloc {
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkDeviceSize offset = 0, size = 0;
  uint8_t* mapped = nullptr;  // of this allocation, for kUpload and kReadback
  void* block = nullptr;      // the allocator's
};
Alloc allocate(const VkMemoryRequirements& need, Mem kind, bool image);
void release(const Alloc& a);

struct Buf {
  VkBuffer handle = VK_NULL_HANDLE;
  Alloc mem;
  VkDeviceSize size = 0;
  uint64_t id = 0;  // never reused: what descriptor sets are kept by
};
Buf make_buffer(VkDeviceSize size, VkBufferUsageFlags usage, Mem kind);
void destroy_buffer(Buf* b);  // at once: the caller knows the GPU is done with it

// --- images --------------------------------------------------------------------------------------

struct Image {
  VkImage handle = VK_NULL_HANDLE;
  Alloc mem;
  VkFormat format = VK_FORMAT_UNDEFINED;
  uint32_t width = 0, height = 0, levels = 0;
  VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
  // The last write, and the stages that have been made to wait for it.
  VkPipelineStageFlags2 write_stage = 0, read_stages = 0;
  VkAccessFlags2 write_access = 0;
  uint64_t used = 0;  // the serial of the last submission whose main command buffer touched it
  uint64_t id = 0;    // never reused
  VkImageView attach = VK_NULL_HANDLE;  // level 0, every aspect
  VkImageView sample = VK_NULL_HANDLE;  // every level; the depth aspect of a depth/stencil image
  VkImageView stencil = VK_NULL_HANDLE;
  std::vector<VkImageView> mips;  // level i + 1 alone, made when it is attached
};
bool is_depth(VkFormat f);
VkImageAspectFlags aspects(VkFormat f);
Image* make_image(VkFormat format, uint32_t width, uint32_t height, uint32_t levels);
// The view of one level to draw into, every aspect.
VkImageView level_view(Image* image, uint32_t level);
// The image and its views go when the submissions that may use them have run.
void drop_image(Image* image);
// Records in `cmd` what must come before `image` is used as given. A write is any use that changes
// the image (and every change of layout is one).
void transition(VkCommandBuffer cmd, Image* image, VkImageLayout layout,
                VkPipelineStageFlags2 stage, VkAccessFlags2 access, bool write);

// --- the ring of submissions ---------------------------------------------------------------------

// Submissions in flight. A frame can submit several passes and both window swaps.
// With unchanged pictures left out on the RG DS, reducing the ring from eight to
// five lowered p95 receive-to-panel time without reducing throughput in recorded
// play (docs/render-cpu.md, #335). A slot still waits for its own fence before reuse.
constexpr uint32_t kSlots = 5;

// The serial of the open submission, from 1.
uint64_t serial();
// The open submission's command buffer, and the one that runs before it (uploads into images the
// open submission has not used).
VkCommandBuffer cmd();
VkCommandBuffer pre_cmd();
// A draw whose pipeline a thread is still making (pipelines.h) is recorded in a command buffer of
// its own, all but the pipeline's bind and the draw itself, which submit() adds once the
// pipeline is there. late_begin(): between passes; cmd() is that buffer until late_end(), after
// which the recording goes on in a further one, in order after it. The caller records a whole
// pass up to the draw between the two and leaves it open.
struct PipelineJob;
struct LateDraw {
  PipelineJob* job;
  uint32_t count, instances, first;
  bool indexed;
};
void late_begin();
void late_end(const LateDraw& draw);
bool late_pending();  // the open submission holds such draws
uint64_t open_draws();  // draws since the last submit()
// Two passes recorded side by side, each in a command buffer of its own (gl_framebuffer.cpp).
// park_buffer(): the current buffer, with its pass open, waits; cmd() is a further one, which
// runs after it. swap_buffers(): cmd() and the waiting one change places; which runs first stays.
// join_buffers(): after both passes are ended, the recording goes on in a buffer after the two.
void park_buffer();
void swap_buffers();
void join_buffers();

// Ends the render pass and submits what is recorded; the next slot's fence is waited for when it
// is needed. Nothing when nothing is recorded and there is nothing to signal. Waits for the
// pipelines of the late draws.
void submit(VkSemaphore signal = VK_NULL_HANDLE);
// What is recorded from here to the next submit() waits for `wait` (a swapchain image's acquire)
// before it writes colour; what was recorded before does not.
void submit_after(VkSemaphore wait);
// Held around every use of the queue: the surfaces can be made and destroyed by another thread
// than the one that draws.
std::mutex& queue_mutex();
std::mutex& present_mutex();  // the same one when there is one queue
// Waits until the presents handed to the presenting thread have been made (window.cpp).
void drain_presents();
// A line about an error or the device, on stderr, and in logcat on Android.
void say(const char* format, ...) __attribute__((format(printf, 1, 2)));
// Submits when needed and waits until submission `s` has run.
void wait_serial(uint64_t s);
void finish();
bool serial_done(uint64_t s);

// Space in the open submission's staging memory (host coherent), valid until it has run.
struct Span {
  VkBuffer buffer;
  VkDeviceSize offset;
  uint8_t* data;
};
Span stage(VkDeviceSize bytes, VkDeviceSize align);

// The uniform ring: a chunk of host coherent memory of the open submission. `epoch` changes with
// the chunk, after which every block has to be written again.
struct UniformChunk {
  Buf buf;
  VkDeviceSize used;
  // Set 0 of this chunk: with no named block, and with the named block in a buffer (by its id).
  struct Set {
    uint64_t named;
    VkDescriptorSet set;
  };
  std::vector<Set> sets;
};
UniformChunk* uniform_chunk(VkDeviceSize need);
uint64_t uniform_epoch();
constexpr VkDeviceSize kUniformRange = 65536;  // the named block's; every chunk has it as tail

// A descriptor set of `layout`, from pools that grow; freed with drop_set().
VkDescriptorSet make_set(VkDescriptorSetLayout layout, VkDescriptorPool* pool);
void drop_set(VkDescriptorSet set, VkDescriptorPool pool);

// Deleted objects, destroyed when the open submission has run.
void drop_buffer(Buf* b);
void drop_view(VkImageView v);
void drop_sampler(VkSampler s);
void drop_pipeline(VkPipeline p);
void drop_shader(VkShaderModule m);

// The query pool of the open submission's occlusion queries: one query, reset.
struct QuerySlot {
  VkQueryPool pool;
  uint32_t index;
};
QuerySlot occlusion_query(uint64_t* result, uint32_t* open);  // result |= its samples, later
void timestamp_begin();
void timestamp_end();
// A time over any number of passes and submissions (GL_TIME_ELAPSED): two timestamps.
uint32_t time_begin();             // the pair's number
void time_end(uint32_t pair);
uint64_t time_result(uint32_t pair);  // ns; its submission has run

// What submit() does before it closes the command buffers (gl_framebuffer.cpp).
void end_pass();
// What the command buffer's bound state is, forgotten with each new one (gl_draw.cpp).
void forget_bound();

}  // namespace vkgl
