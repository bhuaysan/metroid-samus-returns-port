// A headless OpenGL ES 3.2 (or 3.1, glcompat.h) context for pica-replay. No window: Mesa's
// surfaceless platform, a context made current without a surface, and rendering into framebuffer
// objects that are read back.
#pragma once

#include <stdint.h>

namespace headless {

// Creates the context and makes it current. On failure returns false and sets `why`.
bool open(const char** why);

// GL_RENDERER of the current context ("llvmpipe (...)" for Mesa's software renderer).
const char* renderer();

// Clears a `width` x `height` RGBA8 colour buffer to `rgba` (0-255 each), then its top row to
// `top`, and reads it back into `out` (width * height * 4 bytes, rows top first): the smoke test
// of the context, the read-back and the row order. On failure returns false and sets `why`.
bool clear(uint32_t width, uint32_t height, const uint8_t rgba[4], const uint8_t top[4], uint8_t* out,
           const char** why);

}  // namespace headless
