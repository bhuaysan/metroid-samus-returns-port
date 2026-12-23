// The proof for tests/vkgl/run.sh that the validation layer it asks for is loaded and checks
// synchronisation: the Vulkan loader runs a program without a layer it cannot load and says
// nothing. Two known write-after-write hazards on a buffer of vkgl's own device, one between two
// commands of a command buffer and one between two submissions (seen only at submit).
//
//   hazard have    exit 0 where the loader lists VK_LAYER_KHRONOS_validation
//   hazard         makes the two hazards; prints nothing about them itself
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

#include <vector>

#include "vk.h"

using vkgl::check;
using vkgl::dev;
using vkgl::vk;

namespace {

int have() {
  void* lib = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
  if (lib == nullptr) return 1;
  const auto get =
      reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(lib, "vkGetInstanceProcAddr"));
  const auto list = reinterpret_cast<PFN_vkEnumerateInstanceLayerProperties>(
      get(VK_NULL_HANDLE, "vkEnumerateInstanceLayerProperties"));
  uint32_t n = 0;
  if (list(&n, nullptr) != VK_SUCCESS) return 1;
  std::vector<VkLayerProperties> layers(n);
  if (n != 0 && list(&n, layers.data()) < 0) return 1;
  for (const auto& l : layers)
    if (strcmp(l.layerName, "VK_LAYER_KHRONOS_validation") == 0) return 0;
  return 1;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc > 1 && strcmp(argv[1], "have") == 0) return have();
  const char* why = "";
  if (!vkgl::open_device(&why)) {
    printf("no device: %s\n", why);
    return 1;
  }
  const auto fill = reinterpret_cast<PFN_vkCmdFillBuffer>(
      vk.vkGetDeviceProcAddr(dev.device, "vkCmdFillBuffer"));

  VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  bi.size = 256, bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  VkBuffer buffer;
  check(vk.vkCreateBuffer(dev.device, &bi, nullptr, &buffer), "vkCreateBuffer");
  VkMemoryRequirements need;
  vk.vkGetBufferMemoryRequirements(dev.device, buffer, &need);
  VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  ai.allocationSize = need.size, ai.memoryTypeIndex = uint32_t(__builtin_ctz(need.memoryTypeBits));
  VkDeviceMemory memory;
  check(vk.vkAllocateMemory(dev.device, &ai, nullptr, &memory), "vkAllocateMemory");
  check(vk.vkBindBufferMemory(dev.device, buffer, memory, 0), "vkBindBufferMemory");

  VkCommandPoolCreateInfo pi = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  pi.queueFamilyIndex = dev.family;
  VkCommandPool pool;
  check(vk.vkCreateCommandPool(dev.device, &pi, nullptr, &pool), "vkCreateCommandPool");
  VkCommandBufferAllocateInfo ci = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
  ci.commandPool = pool, ci.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, ci.commandBufferCount = 2;
  VkCommandBuffer c[2];
  check(vk.vkAllocateCommandBuffers(dev.device, &ci, c), "vkAllocateCommandBuffers");
  // The first holds two fills with no barrier between them, the second one more.
  for (int i = 0; i < 2; ++i) {
    VkCommandBufferBeginInfo begin = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    check(vk.vkBeginCommandBuffer(c[i], &begin), "vkBeginCommandBuffer");
    for (int k = i; k < 2; ++k) fill(c[i], buffer, 0, VK_WHOLE_SIZE, 0);
    check(vk.vkEndCommandBuffer(c[i]), "vkEndCommandBuffer");
  }
  for (int i = 0; i < 2; ++i) {
    VkCommandBufferSubmitInfo one = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
    one.commandBuffer = c[i];
    VkSubmitInfo2 si = {VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    si.commandBufferInfoCount = 1, si.pCommandBufferInfos = &one;
    check(vk.vkQueueSubmit2(dev.queue, 1, &si, VK_NULL_HANDLE), "vkQueueSubmit2");
  }
  check(vk.vkDeviceWaitIdle(dev.device), "vkDeviceWaitIdle");
  return 0;
}
