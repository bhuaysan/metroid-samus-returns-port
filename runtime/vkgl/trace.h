// The GPU's time pass by pass, over some frames, as a table (vkgl.h trace_passes): a developer's
// switch. Off, every call here is one test of a flag.
#pragma once

#include "vk.h"

namespace vkgl::trace {

extern bool on;

// A render pass: before vkCmdBeginRendering and after vkCmdEndRendering, on the same buffer.
void pass_begin(VkCommandBuffer c, const Image* const colour[2], const Image* depth, uint32_t width,
                uint32_t height, const VkRenderingInfo& info);
void pass_end(VkCommandBuffer c);
// A draw of the pass: its vertices and what its viewport and scissor leave of the target.
void draw(uint64_t vertices, int32_t x0, int32_t y0, int32_t x1, int32_t y1);
void clear_draw();  // a clear inside a pass
// A copy outside a pass, on `c`.
void copy_begin(VkCommandBuffer c, const char* kind, const Image* to, uint32_t width,
                uint32_t height);
void copy_end(VkCommandBuffer c);
// What happens next to the images of earlier passes.
void use(const Image* image, const char* how);

}  // namespace vkgl::trace
