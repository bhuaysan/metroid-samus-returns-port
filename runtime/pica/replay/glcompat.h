// OpenGL ES 3.2 or 3.1 for the replay's renderer. Where 3.2 exists the calls are the core ones;
// on a driver that offers 3.1 only the same calls come from the extensions that carry them:
// GL_EXT_copy_image (glCopyImageSubDataEXT), or GL_OES_copy_image (glCopyImageSubDataOES), and
// GL_EXT_draw_buffers_indexed (glEnableiEXT, glDisableiEXT, glColorMaskiEXT), or
// GL_OES_draw_buffers_indexed (glEnableiOES, glDisableiOES, glColorMaskiOES). Specs:
// https://registry.khronos.org/OpenGL/extensions/EXT/EXT_copy_image.txt,
// https://registry.khronos.org/OpenGL/extensions/OES/OES_copy_image.txt,
// https://registry.khronos.org/OpenGL/extensions/EXT/EXT_draw_buffers_indexed.txt,
// https://registry.khronos.org/OpenGL/extensions/OES/OES_draw_buffers_indexed.txt; all listed
// in docs/reference/SOURCES.md.
#pragma once

#include <EGL/egl.h>
#include <stdint.h>

namespace glcompat {

// A context of its own on `display` in `share`'s group: OpenGL ES 3.2, and 3.1 when 3.2 is
// refused (EGL_BAD_MATCH; EGL_CONTEXT_MINOR_VERSION and the version check are in
// https://registry.khronos.org/EGL/extensions/KHR/EGL_KHR_create_context.txt, listed in
// docs/reference/SOURCES.md). With the environment variable PICA_GL_ES31=1 (read once) only 3.1
// is asked for, so that a host with 3.2 exercises the 3.1 path. EGL_NO_CONTEXT when neither is
// given. Records the minor version of the last context it made (minor()).
EGLContext create_context(EGLDisplay display, EGLConfig config, EGLContext share);

// The minor version of OpenGL ES 3 the last create_context got: 2, 1, or 0 before any (a context
// the app made itself asks for 3.2 and is called as 3.2).
int minor();

// Whether the current context has GL_CLAMP_TO_BORDER and GL_TEXTURE_BORDER_COLOR: core on 3.2
// (and on a context the app made itself), or GL_EXT_texture_border_clamp / GL_OES_texture_border_clamp
// on 3.1. PICA_GL_NO_BORDER_CLAMP=1 in the environment forces false, so the shader fallback is
// tested on a host whose driver has the extension. Specs:
// https://registry.khronos.org/OpenGL/extensions/EXT/EXT_texture_border_clamp.txt and
// https://registry.khronos.org/OpenGL/extensions/OES/OES_texture_border_clamp.txt, both listed in
// docs/reference/SOURCES.md.
bool border_clamp();

// With a context current: if it is 3.1 and lacks an extension the calls below need, prints
// `pica: STOP <what>` and returns false with `why` set; true otherwise (nothing to check on 3.2).
// On success the entry points are resolved (once per process).
bool prepare(const char** why);

// What prepare() checks, as a pure function: `minor` is minor(), `extensions` the GL_EXTENSIONS
// string (the requested minor version is tracked separately from GL_VERSION). Returns null when
// the context has what it needs, else the name of the first missing extension.
const char* missing_extension(int minor, const char* extensions);

// The calls. Core on 3.2 (and on a context the app made, minor() 0); the extension's on 3.1,
// resolved on first use.
void copy_image_sub_data(uint32_t src, uint32_t src_target, int32_t src_level, int32_t src_x,
                         int32_t src_y, int32_t src_z, uint32_t dst, uint32_t dst_target,
                         int32_t dst_level, int32_t dst_x, int32_t dst_y, int32_t dst_z,
                         int32_t w, int32_t h, int32_t d);
void enablei(uint32_t cap, uint32_t index);
void disablei(uint32_t cap, uint32_t index);
void colour_maski(uint32_t index, bool r, bool g, bool b, bool a);

}  // namespace glcompat
