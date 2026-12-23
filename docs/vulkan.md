# The renderer on Vulkan

The replay's renderer (`runtime/pica/replay/`) and the app's presents (`app/jni/`) are written
against a small part of OpenGL ES 3.2 and EGL: about 100 calls. `runtime/vkgl/` implements that
part on Vulkan 1.3. It is linked in place of the system's `libGLESv3` and `libEGL`, so the
renderer's logic (which buffer is held where, draw-once, the texture cache) and its pixel tests
are the same with both, and the two can be compared picture by picture.

It is not a general GL. A call, an enum or a combination it has no implementation for ends the
process with `vkgl: STOP <call> <what>`: never a guess, never a silent GL error.

## Why

RG DS, in play, 2x, 2026-12-23, build a304d7f, 25 s after 100 s of warm-up:

- 40.1 guest frames a second (60 is full speed), 33 % of the sound is silence.
- The render thread is busy all the time: about 1000 ms of each second are inside the replay and
  the presents, about 710 ms of them on the CPU. The rest it is blocked inside the GL driver.
- `libGLES_mali.so` takes 31 % of the app's CPU cycles, the driver's own thread
  `mali-cmar-backe` another 16 %.
- 55 draws a guest frame (110 a picture) and about 14 render passes a picture.

A picture of the game takes two guest frames, 33.3 ms. The render thread needs about 50 ms.

## The device

RG DS: Mali-G52, the vendor's driver `v1.g25p0`, Vulkan 1.3. One queue family (graphics, compute,
transfer), two queues, 64-bit timestamps. All memory is device-local; types: 0 host-coherent
uncached, 1 host-cached not coherent, 2 lazily allocated. D24S8 and RGBA8 are attachments, sampled,
and copied. There: dynamic rendering, synchronization2, extended dynamic state 1 to 3, vertex input
dynamic state, custom border colour, transform feedback, dual source blend, independent blend,
`VK_GOOGLE_display_timing`. Not there: `VK_EXT_depth_clip_control`, depth clamp.

The host's tests run on lavapipe (Mesa's software Vulkan).

## Parts

| File | What |
| --- | --- |
| `shader.h`, `shader.cpp` | GLSL ES 3.10 to SPIR-V through glslang, with the reflection GL needs. No Vulkan call. |
| `vk.h`, `vk.cpp` | libvulkan by `dlopen`, instance, device, memory, the ring of submissions. |
| `state.h`, `gl_*.cpp` | The GL objects and state, each `gl*` function. |
| `egl.cpp` | The `egl*` functions: a context without a surface, and window surfaces as swapchains. |

glslang comes from the NDK (`sources/third_party/shaderc/third_party/glslang`), which both the APK's
and the host's build already need: `runtime/vkgl/shader.cmake` for the host,
`tools/build-glslang.sh <out-dir>` for the device. Nothing of it is copied into this repository.

## Conventions

- **Rows.** GL's row 0 of a framebuffer is the first row in the image's memory, and so is
  Vulkan's with a positive viewport height. Nothing is flipped in offscreen images; textures,
  copies, read-backs, viewports and scissors keep GL's numbers. The winding is the other way
  round in Vulkan's framebuffer coordinates, so front faces are swapped. Only an image of a
  window's swapchain is flipped (negative viewport height, scissor turned).
- **Depth.** GL clips z to -w..w, Vulkan to 0..w. The vertex shader's `main` is wrapped:
  `gl_Position.z = (gl_Position.z + gl_Position.w) * 0.5` at its end, behind the boolean
  specialisation constant 0 (`capture()` turns it off, for transform feedback with the
  rasterisation discarded). The same `main` sets `gl_PointSize = 1.0`, which points need.
- **One pipeline layout for everything**, so that a change of program unbinds nothing:

  | Set | Binding | What |
  | --- | --- | --- |
  | 0 | 0 | the vertex stage's loose uniforms, one std140 block, dynamic offset |
  | 0 | 1 | the fragment stage's loose uniforms, one std140 block, dynamic offset |
  | 0 | 2 | the vertex stage's one named uniform block, dynamic offset |
  | 1 | 0 to 3 | the fragment stage's samplers, combined image samplers |

  A sampler's binding is its place among the program's samplers by first appearance; the texture
  unit a sampler uniform names is looked up at the draw.
- **Varyings** are matched by name when a vertex and a fragment stage meet, by writing the
  vertex stage's locations into a copy of the fragment stage's SPIR-V.

## How work reaches the GPU

- GL calls record into the command buffer of the open submission. A render pass opens at the
  first draw or clear into a framebuffer and closes when the framebuffer changes, when one of its
  images is read, or at a submit. A clear at a pass's start is a load operation.
- Each submission has a second command buffer that runs before the first, for uploads into
  images the open submission has not used yet, so an upload does not close a pass.
- A submission is a slot of a ring. Everything it uses (memory ranges, descriptor sets, deleted
  objects) is freed or reused only when its fence has signalled. The CPU waits only when it needs a
  slot, a read-back or `glFinish`.
- Uniforms, vertices and indices are written into mapped rings; an unchanged uniform block keeps
  its offset.
- Pipelines are kept by everything that is not dynamic state, in a `VkPipelineCache` saved beside
  the program binaries. `glGetProgramBinary` returns the SPIR-V.

What the Okarina port learned about this order of things on the same GPU family is in its
document on Vulkan frame pacing; numbers here are only ever this game's on the RG DS.
