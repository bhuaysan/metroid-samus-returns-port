// PNG files of 8-bit RGBA images for pica-replay's output and its golden compare. Our own writer
// and reader, so that no image library is a dependency: the writer stores the pixels uncompressed
// (deflate "stored" blocks), and the reader takes exactly that kind of file — 8-bit RGBA, not
// interlaced, filter 0 on every row, stored blocks — and refuses any other by name.
// ASSUMPTION: PNG's signature, chunk layout, 8-bit RGBA IHDR (colour type 6, no interlace), row
// filter 0 and deflate stored-block encoding are as this writer emits and this reader expects;
// no saved page here covers PNG, zlib or deflate. Flips if a PNG from another implementation
// (tests/pica/make-png.py uses Python's zlib) is refused by this reader or a checked PNG reader
// refuses this writer's output.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace png {

// An image: `width` x `height` pixels, rows top first, 4 bytes R, G, B, A per pixel.
struct Image {
  uint32_t width = 0, height = 0;
  uint8_t* rgba = nullptr;  // malloc'd, width * height * 4 bytes; release() frees it
};
void release(Image* image);

// ASSUMPTION: PNG's CRC-32 is the reflected CRC with polynomial 0xEDB88320, initial and final
// XOR 0xFFFFFFFF, and a running `crc` (0 to start) as crc32() implements it; no saved page here
// covers PNG. Flips if a chunk CRC written by another implementation (tests/pica/make-png.py)
// does not match crc32().
uint32_t crc32(const uint8_t* bytes, size_t size, uint32_t crc = 0);

// Writes `image` to `path`. On failure returns false and sets `why`.
bool write(const char* path, const Image& image, const char** why);

// Reads `path` into `image` (which must be empty). On failure returns false, sets `why` and
// leaves `image` empty.
bool read(const char* path, Image* image, const char** why);

}  // namespace png
