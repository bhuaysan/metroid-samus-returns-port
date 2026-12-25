// window.h.
#include "window.h"
#include "vkgl.h"

#include <string.h>

#include <condition_variable>
#include <thread>

#include "state.h"

#ifdef __ANDROID__
#include <android/native_window.h>
#endif

namespace vkgl {

namespace {
constexpr uint32_t kImages = 3, kMaxImages = 8;
thread_local bool g_pair = false;
// One more than the submissions that can be in flight: each swap submits, so the wait of an
// acquire semaphore has run when its turn comes again.
constexpr uint32_t kAcquires = kSlots + 2;
constexpr uint32_t kTimes = 64;
}  // namespace

void pair_swaps(bool enabled) { g_pair = enabled; }

struct Window {
  bool pairs = false, can_pair = false;
  void* native = nullptr;
  VkSurfaceKHR surface = VK_NULL_HANDLE;
  VkSwapchainKHR chain = VK_NULL_HANDLE;
  uint32_t width = 0, height = 0, count = 0;
  Image image[kMaxImages];
  VkSemaphore acquired[kAcquires] = {}, presented[kMaxImages] = {};
  uint32_t acquire_at = 0;
  int current = -1;  // the acquired image
  bool lost = false, stale = false;
  // The presenting thread's, under its mutex: presents handed to it and not made yet, and what
  // the made ones answered.
  uint32_t pending = 0;
  bool present_stale = false, present_lost = false;
  VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;
  // Display times: the pictures swapped are numbered from 1; `at` is the next one's asked time.
  uint32_t swaps = 0, newest = 0;  // the newest id a time has come back for
  int64_t at = 0;
  int64_t refresh = 0;  // the display's refresh period, 0: not told
  struct {
    uint32_t id;
    int64_t time;
  } shown[kTimes] = {};
};

namespace {

#ifndef __ANDROID__
const HeadlessWindow* headless(const Window& w) { return static_cast<HeadlessWindow*>(w.native); }
#endif

// Presents on a thread of their own: vkQueuePresentKHR returns only when the GPU has done what
// the picture waits for on some drivers (the RG DS's Mali: 5 ms a present on average, 1.2 ms with
// the queue idle before), which the drawing thread must not wait for. A swapchain is used by one
// thread at a time: the drawing thread waits for a window's presents before it touches it again.
struct Present {
  Window* w;
  VkSemaphore wait;
  uint32_t index, id;
  uint64_t at;
};
struct Presenter {
  std::mutex mu;
  std::condition_variable work, done;
  Present ring[16];
  uint32_t head = 0, count = 0, pending = 0;
};
Presenter* g_presenter = nullptr;  // made with the first window, never destroyed

void present_one(const Present& p) {
  VkPresentInfoKHR info = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
  info.waitSemaphoreCount = 1, info.pWaitSemaphores = &p.wait;
  info.swapchainCount = 1, info.pSwapchains = &p.w->chain, info.pImageIndices = &p.index;
  VkPresentTimeGOOGLE time = {p.id, p.at};
  VkPresentTimesInfoGOOGLE times = {VK_STRUCTURE_TYPE_PRESENT_TIMES_INFO_GOOGLE};
  times.swapchainCount = 1, times.pTimes = &time;
  if (dev.display_timing) info.pNext = &times;
#ifndef __ANDROID__
  static_cast<HeadlessWindow*>(p.w->native)->asked = int64_t(p.at);
#endif
  VkResult r;
  {
    std::lock_guard<std::mutex> lock(present_mutex());
    r = vk.vkQueuePresentKHR(dev.present, &info);
  }
  std::lock_guard<std::mutex> lock(g_presenter->mu);
  if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR) {
    p.w->present_stale = true;
  } else if (r != VK_SUCCESS) {
    say("vkgl: vkQueuePresentKHR failed with VkResult %d", int(r));
    p.w->present_lost = true;
  }
}

void present_loop() {
  Presenter& q = *g_presenter;
  std::unique_lock<std::mutex> lock(q.mu);
  for (;;) {
    q.work.wait(lock, [&q] { return q.count != 0; });
    const Present p = q.ring[q.head];
    q.head = (q.head + 1) % 16, --q.count;
    lock.unlock();
    present_one(p);
    lock.lock();
    --p.w->pending, --q.pending;
    q.done.notify_all();
  }
}

void hand_over(const Present& p) {
  Presenter& q = *g_presenter;
  std::unique_lock<std::mutex> lock(q.mu);
  q.done.wait(lock, [&q] { return q.count < 16; });
  q.ring[(q.head + q.count) % 16] = p;
  ++q.count, ++q.pending, ++p.w->pending;
  q.work.notify_one();
}

// Waits for the window's presents and takes what they answered.
void wait_presented(Window* w) {
  std::unique_lock<std::mutex> lock(g_presenter->mu);
  g_presenter->done.wait(lock, [w] { return w->pending == 0; });
  w->stale |= w->present_stale, w->lost |= w->present_lost;
  w->present_stale = w->present_lost = false;
}

VkSemaphore make_semaphore() {
  VkSemaphoreCreateInfo ci = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
  VkSemaphore s;
  check(vk.vkCreateSemaphore(dev.device, &ci, nullptr, &s), "vkCreateSemaphore");
  return s;
}

// Both queues idle; the window's presents have been made.
void wait_queue() {
  {
    std::lock_guard<std::mutex> lock(queue_mutex());
    check(vk.vkQueueWaitIdle(dev.queue), "vkQueueWaitIdle");
  }
  std::lock_guard<std::mutex> lock(present_mutex());
  if (dev.present != dev.queue) check(vk.vkQueueWaitIdle(dev.present), "vkQueueWaitIdle");
}

// The views and semaphores of the swapchain's images; the queue is idle.
void drop_images(Window* w) {
  for (uint32_t i = 0; i < w->count; ++i) {
    vk.vkDestroyImageView(dev.device, w->image[i].attach, nullptr);
    w->image[i] = Image();
  }
  w->count = 0;
}

void drop_semaphores(Window* w) {
  for (VkSemaphore& s : w->acquired) {
    if (s != VK_NULL_HANDLE) vk.vkDestroySemaphore(dev.device, s, nullptr);
    s = VK_NULL_HANDLE;
  }
  for (VkSemaphore& s : w->presented) {
    if (s != VK_NULL_HANDLE) vk.vkDestroySemaphore(dev.device, s, nullptr);
    s = VK_NULL_HANDLE;
  }
}

// The swapchain for the surface as it is now, in place of the one before. False: the surface is
// gone or gives no swapchain now.
bool make_chain(Window* w, WindowError* error) {
  VkSurfaceCapabilitiesKHR caps;
  VkResult r = vk.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(dev.physical, w->surface, &caps);
  *error = WindowError::kNativeWindow;
  if (r != VK_SUCCESS) return false;
  if (!(caps.supportedTransforms & caps.currentTransform) ||
      caps.currentTransform != VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
    stop("eglCreateWindowSurface", "a surface with the transform 0x%x, not the identity",
         unsigned(caps.currentTransform));
  uint32_t n = 0;
  if (vk.vkGetPhysicalDeviceSurfaceFormatsKHR(dev.physical, w->surface, &n, nullptr) != VK_SUCCESS)
    return false;
  std::vector<VkSurfaceFormatKHR> formats(n);
  if (vk.vkGetPhysicalDeviceSurfaceFormatsKHR(dev.physical, w->surface, &n, formats.data()) < 0)
    return false;
  bool rgba = false;
  for (const VkSurfaceFormatKHR& f : formats)
    rgba |= f.format == VK_FORMAT_R8G8B8A8_UNORM &&
            f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
  if (!rgba) stop("eglCreateWindowSurface", "a surface without RGBA8");
  const VkImageUsageFlags usage =
      VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  if ((caps.supportedUsageFlags & usage) != usage)
    stop("eglCreateWindowSurface", "a surface whose images have the usage 0x%x only",
         unsigned(caps.supportedUsageFlags));
  VkExtent2D size = caps.currentExtent;
#ifndef __ANDROID__
  if (size.width == UINT32_MAX) size = {headless(*w)->width, headless(*w)->height};
#endif
  if (size.width == 0 || size.height == 0) return false;
  VkSwapchainCreateInfoKHR ci = {VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
  ci.surface = w->surface;
  // Two pairs plus the displayed image. Regular surfaces keep their original count.
  const uint32_t wanted = w->pairs ? 5 : kImages;
  ci.minImageCount = caps.minImageCount > wanted ? caps.minImageCount : wanted;
  if (caps.maxImageCount != 0 && ci.minImageCount > caps.maxImageCount)
    ci.minImageCount = caps.maxImageCount;
  ci.imageFormat = VK_FORMAT_R8G8B8A8_UNORM;
  ci.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
  ci.imageExtent = size;
  ci.imageArrayLayers = 1;
  ci.imageUsage = usage;
  ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
  ci.preTransform = caps.currentTransform;
  ci.compositeAlpha = caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR
                          ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR
                          : VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
  ci.presentMode = w->mode;
  ci.clipped = VK_TRUE;
  ci.oldSwapchain = w->chain;
  if (w->chain != VK_NULL_HANDLE) wait_queue();
  VkSwapchainKHR chain = VK_NULL_HANDLE;
  r = vk.vkCreateSwapchainKHR(dev.device, &ci, nullptr, &chain);
  *error = r == VK_ERROR_NATIVE_WINDOW_IN_USE_KHR ? WindowError::kInUse : WindowError::kAlloc;
  drop_images(w);
  if (w->chain != VK_NULL_HANDLE) vk.vkDestroySwapchainKHR(dev.device, w->chain, nullptr);
  drop_semaphores(w);
  w->chain = chain;
  if (r != VK_SUCCESS) {
    w->chain = VK_NULL_HANDLE;
    say("vkgl: vkCreateSwapchainKHR failed with VkResult %d", int(r));
    return false;
  }
  uint32_t count = kMaxImages;
  VkImage images[kMaxImages];
  if (vk.vkGetSwapchainImagesKHR(dev.device, chain, &count, images) != VK_SUCCESS)
    stop("eglCreateWindowSurface", "more than %u swapchain images", kMaxImages);
  for (uint32_t i = 0; i < count; ++i) {
    Image& im = w->image[i];
    im.handle = images[i];
    im.format = VK_FORMAT_R8G8B8A8_UNORM;
    im.width = size.width, im.height = size.height, im.levels = 1;
    VkImageViewCreateInfo view = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = im.handle, view.viewType = VK_IMAGE_VIEW_TYPE_2D, view.format = im.format;
    view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    check(vk.vkCreateImageView(dev.device, &view, nullptr, &im.attach), "vkCreateImageView");
    w->presented[i] = make_semaphore();
  }
  w->count = count;
  w->can_pair = w->pairs && count > caps.minImageCount;
  for (VkSemaphore& s : w->acquired) s = make_semaphore();
  w->width = size.width, w->height = size.height;
  w->current = -1, w->stale = false;
  w->refresh = 0;
  if (dev.display_timing) {
    VkRefreshCycleDurationGOOGLE cycle = {};
    if (vk.vkGetRefreshCycleDurationGOOGLE(dev.device, chain, &cycle) == VK_SUCCESS)
      w->refresh = int64_t(cycle.refreshDuration);
  }
  *error = WindowError::kNone;
  return true;
}

void take_times(Window* w) {
  if (!dev.display_timing || w->chain == VK_NULL_HANDLE) return;
  VkPastPresentationTimingGOOGLE past[16];
  for (;;) {
    uint32_t n = 16;
    const VkResult r = vk.vkGetPastPresentationTimingGOOGLE(dev.device, w->chain, &n, past);
    if (r != VK_SUCCESS && r != VK_INCOMPLETE) return;
    for (uint32_t i = 0; i < n; ++i) {
      w->shown[past[i].presentID % kTimes] = {past[i].presentID,
                                              int64_t(past[i].actualPresentTime)};
      if (past[i].presentID > w->newest) w->newest = past[i].presentID;
    }
    if (r == VK_SUCCESS || n == 0) return;
  }
}

}  // namespace

void drain_presents() {
  if (g_presenter == nullptr) return;
  std::unique_lock<std::mutex> lock(g_presenter->mu);
  g_presenter->done.wait(lock, [] { return g_presenter->pending == 0; });
}

Window* window_create(void* native, WindowError* error) {
  *error = WindowError::kAlloc;
  if (!dev.swapchain) {
    say("vkgl: the Vulkan device has no window surfaces");
    return nullptr;
  }
  *error = WindowError::kNativeWindow;
  if (native == nullptr) return nullptr;
  static std::once_flag once;
  std::call_once(once, [] {
    g_presenter = new Presenter;
    std::thread(present_loop).detach();
  });
  Window* w = new Window;
  w->native = native;
  w->pairs = g_pair;
#ifdef __ANDROID__
  VkAndroidSurfaceCreateInfoKHR ci = {VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR};
  ci.window = static_cast<ANativeWindow*>(native);
  VkResult r = vk.vkCreateAndroidSurfaceKHR(dev.instance, &ci, nullptr, &w->surface);
#else
  VkHeadlessSurfaceCreateInfoEXT ci = {VK_STRUCTURE_TYPE_HEADLESS_SURFACE_CREATE_INFO_EXT};
  VkResult r = vk.vkCreateHeadlessSurfaceEXT(dev.instance, &ci, nullptr, &w->surface);
#endif
  VkBool32 presents = VK_FALSE;
  if (r == VK_SUCCESS)
    r = vk.vkGetPhysicalDeviceSurfaceSupportKHR(dev.physical, dev.family, w->surface, &presents);
  if (r != VK_SUCCESS || !presents || !make_chain(w, error)) {
    say("vkgl: no window surface (VkResult %d, presentable %d)", int(r), int(presents));
    if (r == VK_ERROR_NATIVE_WINDOW_IN_USE_KHR) *error = WindowError::kInUse;
    const WindowError why = *error;
    window_destroy(w);
    *error = why;
    return nullptr;
  }
  return w;
}

void window_destroy(Window* w) {
  if (w->chain != VK_NULL_HANDLE) {
    wait_presented(w);
    wait_queue();
    drop_images(w);
    vk.vkDestroySwapchainKHR(dev.device, w->chain, nullptr);
    drop_semaphores(w);
  }
  if (w->surface != VK_NULL_HANDLE) vk.vkDestroySurfaceKHR(dev.instance, w->surface, nullptr);
  delete w;
}

void window_size(const Window* w, int* width, int* height) {
  *width = int(w->width), *height = int(w->height);
}

static Image* acquired_image(Window* w, VkSemaphore ready, uint32_t index) {
  w->acquire_at = (w->acquire_at + 1) % kAcquires;
  w->current = int(index);
  // What the image holds is gone; the first barrier chains onto the acquire's wait.
  Image& im = w->image[index];
  im.layout = VK_IMAGE_LAYOUT_UNDEFINED;
  im.write_stage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
  im.write_access = 0, im.read_stages = 0;
  submit_after(ready);
  return &im;
}

Image* window_image(Window* w) {
  if (w->current >= 0) return &w->image[w->current];
  wait_presented(w);
  if (w->lost) return nullptr;
#ifndef __ANDROID__
  if (headless(*w)->lost) {
    w->lost = true;
    return nullptr;
  }
  if (headless(*w)->width != w->width || headless(*w)->height != w->height) w->stale = true;
#endif
  WindowError error;
  for (int attempt = 0; attempt < 2; ++attempt) {
    if ((w->stale || w->chain == VK_NULL_HANDLE) && !make_chain(w, &error)) break;
    const VkSemaphore ready = w->acquired[w->acquire_at];
    uint32_t index = 0;
    const VkResult r = vk.vkAcquireNextImageKHR(dev.device, w->chain, UINT64_MAX, ready,
                                                VK_NULL_HANDLE, &index);
    if (r == VK_ERROR_OUT_OF_DATE_KHR) {
      w->stale = true;
      continue;
    }
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) {
      say("vkgl: vkAcquireNextImageKHR failed with VkResult %d", int(r));
      break;
    }
    w->stale = r == VK_SUBOPTIMAL_KHR;  // remade after this picture
    return acquired_image(w, ready, index);
  }
  w->lost = true;
  return nullptr;
}

bool window_swap(Window* w) {
  Image* im = window_image(w);
  if (im == nullptr) return false;
  const uint32_t index = uint32_t(w->current);
  flush_image(im);
  transition(cmd(), im, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
             VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, 0, false);
  submit(w->presented[index]);
  w->current = -1;
  // Take the endpoint buffer before handing the midpoint to the presenter. On the RG DS
  // a second acquire after hand-over would wait for the GPU to finish the first picture.
  // Never wait here with an image still held. If none is free the ordinary acquire after
  // the present handles it, including any swapchain recreation.
  if (g_pair && w->can_pair && !w->stale) {
    const VkSemaphore ready = w->acquired[w->acquire_at];
    uint32_t next = 0;
    const VkResult r = vk.vkAcquireNextImageKHR(dev.device, w->chain, 0, ready, VK_NULL_HANDLE, &next);
    if (r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR) {
      acquired_image(w, ready, next);
      if (r == VK_SUBOPTIMAL_KHR) w->stale = true;
    } else if (r == VK_ERROR_OUT_OF_DATE_KHR) {
      w->stale = true;
    } else if (r != VK_NOT_READY && r != VK_TIMEOUT) {
      check(r, "vkAcquireNextImageKHR for picture pair");
    }
  }
  hand_over({w, w->presented[index], index, ++w->swaps, uint64_t(w->at)});
  w->at = 0;
  return true;
}

void window_interval(Window* w, int interval) {
  VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;
  if (interval == 0) {
    uint32_t n = 0;
    check(vk.vkGetPhysicalDeviceSurfacePresentModesKHR(dev.physical, w->surface, &n, nullptr),
          "vkGetPhysicalDeviceSurfacePresentModesKHR");
    std::vector<VkPresentModeKHR> modes(n);
    check(vk.vkGetPhysicalDeviceSurfacePresentModesKHR(dev.physical, w->surface, &n, modes.data()),
          "vkGetPhysicalDeviceSurfacePresentModesKHR");
    for (const VkPresentModeKHR m : modes)
      if (m == VK_PRESENT_MODE_MAILBOX_KHR ||
          (m == VK_PRESENT_MODE_IMMEDIATE_KHR && mode != VK_PRESENT_MODE_MAILBOX_KHR))
        mode = m;
    if (mode == VK_PRESENT_MODE_FIFO_KHR)
      stop("eglSwapInterval", "0 on a surface with neither MAILBOX nor IMMEDIATE");
  } else if (interval != 1) {
    stop("eglSwapInterval", "%d", interval);
  }
  if (mode != w->mode) w->mode = mode, w->stale = true;
}

void window_leave(Window* w) {
  if (w->current >= 0) submit();
}

uint64_t window_next_frame(const Window* w) { return uint64_t(w->swaps) + 1; }
void window_present_at(Window* w, int64_t time) { w->at = time; }
bool window_refresh(const Window* w, int64_t* ns) {
  if (w->refresh <= 0) return false;
  *ns = w->refresh;
  return true;
}

Shown window_present_time(Window* w, uint64_t id, int64_t* time) {
  wait_presented(w);
  take_times(w);
  if (id == 0 || id > w->swaps) return Shown::kGone;
  const auto& s = w->shown[id % kTimes];
  if (s.id == uint32_t(id)) {
    *time = s.time;
    return Shown::kKnown;
  }
  // The driver reports pictures in order: one older than the newest reported is not coming.
  return id <= w->newest || w->swaps - id >= kTimes ? Shown::kGone : Shown::kPending;
}

}  // namespace vkgl
