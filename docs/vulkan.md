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

llvmpipe draws the right pixels also where a barrier is missing or late (#308), so
`tests/vkgl/run.sh` runs the GL tests a second time under the Khronos validation layer with its
synchronisation checks, and fails on any message. It takes the layer of `VKGL_VALIDATION=<dir>`
(an unpacked package or SDK) or the installed one, and first makes two known hazards to prove that
it is loaded and checks: the loader says nothing about a layer it cannot load. Without a layer the
run is a skip line. It added 15 s on a 16-core host with `MSR_JOBS=4` (layer 1.4.363, 2026-12-23).

## Parts

| File | What |
| --- | --- |
| `shader.h`, `shader.cpp` | GLSL ES 3.10 to SPIR-V through glslang, with the reflection GL needs. No Vulkan call. |
| `vk.h`, `vk.cpp` | libvulkan by `dlopen`, instance, device, memory, the ring of submissions. |
| `pipelines.h`, `gl_pipelines.cpp` | The pipelines by content, the list of them and the threads that make them before play. |
| `gl_pipeline_profile.cpp` | A developer's table of where the time of the listed pipelines goes. |
| `state.h`, `gl_*.cpp` | The GL objects and state, each `gl*` function. |
| `egl.cpp` | The `egl*` functions: a context without a surface, and window surfaces as swapchains. |

glslang comes from the NDK (`sources/third_party/shaderc/third_party/glslang`), which both the APK's
and the host's build already need: `runtime/vkgl/shader.cmake` for the host,
`tools/build-glslang.sh <out-dir>` for the device. Nothing of it is copied into this repository.

## Display times

vkgl offers `eglPresentationTimeANDROID` and the frame timestamps' present time over
`VK_GOOGLE_display_timing`; the compositor's timing has no counterpart there. The app then takes
each picture's deadline and present time from the choreographer's frame timelines
(`app/jni/vsync.h`, API 33) and the refresh period from the swapchain
(`eglGetRefreshCycleDurationVKGL`, vkgl's own name), and queues as it did with EGL's. Without a
timeline nothing is queued: no deadline is made up.

On the RG DS (2026-12-23):

- The driver tells a picture's present time only after later presents: four, for 900 of 906
  pictures (5 to 7 for the others), 120 to 230 ms after the swap. A pending time therefore says
  nothing about the display, and vkgl says so (`EGL_VKGL_late_present_times`).
- The choreographer is the app's, one for both panels. The bottom panel's presents came on the
  same refreshes as the top's: +0.001 and +0.002 ms apart in the mean of two runs.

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
  Draws that move to a framebuffer sharing no image with the running pass do not close it: it is
  set aside and the two are recorded side by side, a command buffer each (#308). Anything recorded
  outside a pass closes the waiting one first (it would run before it): that one alone while the
  current has not begun, else both. Not while an occlusion query runs or passes are timed or traced, and not for the
  window.
- Each submission has a second command buffer that runs before the first, for uploads into
  images the open submission has not used yet, so an upload does not close a pass.
- A submission is made at a swap, at a wait for a result, and every 48 draws where the
  framebuffer changes, but not while it holds draws that wait for a pipeline (below). At 4096
  draws it is made whatever it holds (`kOpenDraws`, #318): deleted objects are freed only after
  a submission, and frames that are replayed and not presented have no swap.
- A submission is a slot of a ring. Everything it uses (memory ranges, descriptor sets, deleted
  objects) is freed or reused only when its fence has signalled. The CPU waits only when it needs a
  slot, a read-back or `glFinish`.
- Uniforms, vertices and indices are written into mapped rings; an unchanged uniform block keeps
  its offset.
- Pipelines are kept by everything that is not dynamic state, in a `VkPipelineCache` saved beside
  the program binaries. `glGetProgramBinary` returns the SPIR-V and the GLSL it came from.

## Pipelines before play

A pipeline made in a draw stalls it: RG DS, in play from a savestate, no `VkPipelineCache`,
2026-12-23, ticket #290: 28 pipelines in 30 s, 5.7 s in all, the longest 0.63 s.

- A pipeline is named by the FNV-1a of each stage's GLSL and by its state (`Key`,
  `PipelineId`), not by a program: a program linked again, loaded from its binary or linked as a
  pair instead of separate stages finds the pipeline made for the same text. Pipelines are kept
  until the process ends.
- `shader-cache/pipelines.list` holds the GLSL and the state of every pipeline the runs drew with,
  written by the saving thread when it changed. An entry no draw took in 64 runs is left out. A
  file that is damaged, of another version or device, or out of range is ignored with a line.
- Before the guest starts, the app makes the listed pipelines on 3 threads (`start_pipelines`).
  A draw waits only for its own, when a thread is making it. The threads compile the GLSL again,
  so the list is good after a change of the SPIR-V translation, of the driver or of the cache.
- Measured there with 28 listed: 0 pipelines in draws; before play 0.39 s with the cache, 3.5 to
  3.7 s without it.
- Not covered: a first run (no list), and an update that changes the GLSL the renderer writes
  (the changed shaders' entries compile but no draw names them). Transform feedback pipelines
  (the tests') are not listed.
- A pipeline no earlier run made does not stop its draw (`vk.h`, `late_begin`). The pass ends
  before the draw, which gets a command buffer of its own with a pass of its own holding
  everything but the pipeline's bind and the draw; the recording goes on in a further buffer, and
  3 threads (`set_draw_threads`) make the pipeline. The submit adds the bind and the draw, after
  waiting for them; the drawing thread makes those no thread has started. So the new pipelines of
  a submission are made at the same time, and nothing is drawn without its pipeline. A draw that
  counts samples (an occlusion query), records into a buffer or is timed makes its own, as does
  the process's first. The threads take every core, at their starter's priority: the app holds
  the drawing thread to one, and on it they gained nothing (held 3.7 to 4.7 s of the 15 s
  instead of 2.0 to 2.1).
- Measured on the RG DS with `--ei pipetest 3`, 28 pipelines in 15 s of play from a savestate,
  2026-12-23, #297: stopped for them 5.6 to 6.0 s in the draws before, 2.0 to 2.1 s at the
  submits after; the longest stop about 3.2 s (18 in the first picture, one after another) and
  0.95 s.
- The run's END is followed by the count of pipelines made in draws, their longest time, how
  many of them were listed, and the waits. `--ei pipetest 1` runs without reading the cache,
  `2` without the list, `3` without both; the files stay.

Where the time of one cold pipeline goes, RG DS, the listed pipelines of a run (vertex GLSL 6
to 10 KB, fragment 2 to 6 KB), no guest running, 2026-12-23, ticket #297
(`--ei pipetest 1+4*what+65536*count`, `set_pipeline_profile`):

| Part | Time |
| --- | --- |
| GLSL to SPIR-V, vertex | 30 to 50 ms |
| GLSL to SPIR-V, fragment | 9 to 22 ms |
| join, both `vkCreateShaderModule` | under 1 ms |
| `vkCreateGraphicsPipelines` | 215 to 570 ms |
| inside it, the vertex stage (creation feedback) | 200 to 540 ms |
| inside it, the fragment stage | 50 to 180 ms, beside the vertex stage, not after it |

- The same pipeline again from another empty cache costs the same: the driver keeps nothing of
  its own. From the same cache, the same two shaders with another state cost 0.4 ms, and a
  vertex stage seen with another fragment stage about 110 ms instead of 500.
- `VK_PIPELINE_CREATE_DISABLE_OPTIMIZATION_BIT` changes nothing: the same times, and the
  optimised pipeline then comes from the cache.
- Pipelines that hold each stage with a stand-in for the other (vertex with a constant fragment
  stage, a vertex stage of zeros with the fragment stage) leave nothing the joint one can use.
  The vertex stage costs about half when the fragment stage reads none of its outputs.
- 12 pipelines on 1, 2, 3 and 4 threads: 5.0, 3.6, 2.7 and 2.4 s.
- New pipelines come together: of 28 made in 15 s of play from a savestate, 18 were in the first
  picture drawn and 5 in one other.
- The vertex translation's temporaries and outputs as variables of their own instead of two
  arrays: about 10 % less per pipeline with a new vertex stage.
- spirv-opt (the NDK's SPIRV-Tools) with local passes and no inlining saves 0 to 20 % of the
  pipeline and itself takes 55 to 125 ms; `DontInline` on the functions changes nothing.

What the Okarina port learned about this order of things on the same GPU family is in its
document on Vulkan frame pacing; numbers here are only ever this game's on the RG DS.

## Vertex stages ahead of play: taken in part, not built (#307)

The idea: at the first start, translate the game's vertex programs and make each pipeline with a
stand-in fragment stage, so that the draw's pipeline finds its vertex stage in the cache. With a
simple stand-in it never does, with a generated one in 50 of 80 pipelines. It would help only the
first play on a device, and which stand-ins to make is not known ahead: not in the code.

The vertex programs are known ahead:

- The RomFS holds 55 `.bshdat` files, each with one SHBIN at byte 0x80: 29 distinct programs, all
  of which `vertex_from_shbin` translates (host).
- The 45 game vertex shaders in the RG DS's pipeline list (24 of this translation, 21 of the one
  before #297) are all a file's program, seen 14 of the 29. They differ from it only in loop
  bounds and `aL` starts, which come from integer uniforms the game sets at the draw: 5 of the 29
  programs loop, the 4 seen in play in 2 to 5 variants each. One program also has an instanced
  variant.

The fragment stages are not: the program list's walk (`shaderlist.cpp`) reads the materials of
`.zar`, `.zsi` and `.cmb` files, and this RomFS has none among its 810 files. And the driver's
vertex stage depends on them. RG DS, the listed
pipelines, a stand-in's pipeline made into an empty cache and then the draw's from the same cache,
2026-12-23; the vertex stage of the draw's pipeline by creation feedback, median:

| Made first | Pipelines | Vertex stage then, ms |
| --- | --- | --- |
| nothing (cold) | 40 | 337 |
| a constant colour; reads all, none, or the outputs the draw's reads; with and without its depth write and `discard`; other attribute formats | 40 | 336 to 339 |
| reads exactly the components the draw's reads, with and without its depth write and `discard` | 70 | 345 to 349 |
| the same with the draw's two outputs, depth formula and state | 69 | 347 |
| the draw's own fragment shader with one product added | 63 | 86 |
| the draw's own two shaders with another state | 137 | whole pipeline found, 0 to 1 |
| `combiner_glsl()`'s text of a hand-written combiner that reads the draw's inputs, same components in the same order: units, lighting and W-depth switched as in the draw's | 80 | 111 (37 at 100 or less) |
| the same with the draw's fog, alpha test and lighting tables switched on too | 80 | 110 (38 at 100 or less) |

Between two of the game's fragment shaders a seen vertex stage cost 54 ms (median of 25, 7 of them
200 ms or more). What a fragment stage must share with the draw's for this is not known.

The generated stand-ins (the last two rows) are bimodal: in 50 of the 80 pipelines the vertex
stage cost what it did after the draw's own shader with one product added (median 78 ms), in the
other 30 as much as cold (median 442 ms), and the two stand-ins agreed in all 80. They were taken
in 5 of 20 pipelines whose draw samples unit 1 or 2, and in 45 of 60 of the others. That is short
of the aim (100 ms or less for most pipelines), and the switches would have to be guessed for
programs not met: the 15 programs of the list needed 21 and 31 distinct stand-ins (1 to 3 and 1
to 6 each).

The driver offers neither `VK_EXT_graphics_pipeline_library` nor `VK_KHR_pipeline_library` nor
`VK_EXT_shader_object`.

## Early depth for the W-buffer: tried, no gain (#294)

The scene's programs write `gl_FragDepth`, so a hidden fragment is shaded before the depth test
rejects it. Tried: compute the W depth first, read the depth in the tile
(`VK_EXT_shader_tile_image`), and `discard` when the draw's test is certain to fail, before the
textures and combiners. The depth test and write stayed as they were. It made the RG DS slower
and is not in the code.

RG DS, in play from the quick savestate at 2x, 15 s windows, 2026-12-23. Scene pass: the
480x800 pass of 112 draws (`--ei profile 3`). GPU: the replay's timer query per guest frame.

| Reading in | Scene pass, ms | GPU, ms | Guest frames/s |
| --- | --- | --- | --- |
| no program (before) | 10.9, 11.1, 11.1 | 17.0, 17.1, 17.1 | 54.7, 54.3, 54.5 |
| every W program | 14.8, 14.7 | 19.6, 19.6 | 48.2, 48.2 |
| every W program, switched off by push constant | 11.2, 11.3 | 17.5, 17.5 | not noted |
| lit, or two textures or more | 13.2, 13.2, 13.0 | 18.4, 18.2, 18.3 | 50.6, 50.8, 50.7 |
| lit with a texture | 13.1, 13.0, 13.0 | 18.4, 18.4, 18.2 | 50.9, 51.0, 50.9 |

What was learned, for another try:

- The driver offers `shaderTileImageDepthReadAccess` and reads from helper invocations.
- The cost comes with the reads that run (the switched-off row). Inference, not measured: a
  coherent read waits for the earlier fragments of the pixel, which write their depth late here.
- The non-coherent read is no way out for a draw that writes depth: the Vulkan specification,
  "Fragment Shader Tile Image Reads", has nothing to synchronise it with writes inside a draw.
- A fragment shader with implicit-LOD `texture()` cannot discard single fragments without
  changing its neighbours' derivatives. Tried: discard only a whole 2x2 quad (fine derivatives of
  the test's result).
- The NDK's glslang has no `GL_EXT_shader_tile_image`: `OpDepthAttachmentReadEXT` was put into
  the SPIR-V by hand. lavapipe (Mesa 26.3.2) does not have the extension, so the host cannot run
  such a path.
- Not checked: that the pictures stay the same on the device. The path was dropped before that.

Specifications: <https://registry.khronos.org/vulkan/specs/latest/html/vkspec.html>,
<https://registry.khronos.org/SPIR-V/specs/unified1/SPIRV.html>.

## Render CPU time and repeated presents (#335)

In recorded play on the RG DS, the render thread used 13.00 ms of CPU per
guest frame in the slowest quarter, down from 16.64 ms. The app avoids presents
that repeat both screens, and the renderer limits Vulkan to five submissions
in flight. Top receive-to-panel time fell from 69.5 to 60.2 ms at the median
and from 90.0 to 87.2 ms at the 95th percentile. See the [measurements and
picture checks](render-cpu.md) for the runs and timing definitions.
