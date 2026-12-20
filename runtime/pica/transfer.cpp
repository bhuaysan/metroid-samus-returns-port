// DisplayTransfer and TextureCopy (transfer.h).
#include "transfer.h"

#include <stddef.h>
#include <string.h>

#include "pica.h"

namespace pica {

bool transfer_sizes(const Transfer& t, uint32_t* in_bytes, uint32_t* out_bytes) {
  if (t.in_w > 2048 || t.in_h > 2048) return false;
  if (t.flags == 0x4400) {
    if (t.out_w != t.in_w || t.out_h != t.in_h) return false;
    if (t.in_w % 8 != 0 || t.in_w < 64) return false;
    if (t.in_h % 8 != 0 || t.in_h < 16) return false;
    *in_bytes = t.in_w * t.in_h * 2;
    *out_bytes = t.out_w * t.out_h * 2;
    return true;
  }
  if (t.flags == 0x02000020) {
    if (t.out_w != t.in_w || t.out_h != t.in_h) return false;
    if (t.in_w % 64 != 0 || t.in_w < 64) return false;
    if (t.in_h % 16 != 0 || t.in_h < 32) return false;
    *in_bytes = t.in_w * t.in_h * 4;
    // The output is the (w/2) x (h/2) image: gbatek "3DS GPU", GPU_MEMCOPY_DISPLAY_SIZE,
    // "Input size before downscale (the output size is the same, unless downscale was used)",
    // and GPU_MEMCOPY_FLAGS bits 24-25, "2=WidthAndHeight/2". Its RGBA8 span is the halved one.
    *out_bytes = (t.in_w / 2) * (t.in_h / 2) * 4;
    return true;
  }
  const bool crop = (t.flags & 4) != 0, half = (t.flags >> 24 & 3) == 1;
  if ((t.flags & ~0x01000004u) != 0x1000 || (crop && half)) return false;
  if (t.out_w > t.in_w || t.out_h > t.in_h) return false;
  if (half ? t.out_w != t.in_w || t.out_h != t.in_h
           : !crop && t.out_w != t.in_w)
    return false;
  const uint32_t out_w = half ? t.out_w / 2 : t.out_w;
  if (t.in_w % 16 != 0 || t.in_w < 64 || out_w % 16 != 0 || out_w < 64) return false;
  if (t.in_h % 8 != 0 || t.in_h < 16 || t.out_h % 8 != 0 || t.out_h < 16) return false;
  *in_bytes = t.in_w * t.in_h * 4;
  *out_bytes = out_w * t.out_h * 3;
  return true;
}

// An input pixel is the bytes A, B, G, R (COLORBUFFER_FORMAT, "reverse byte order"); the output
// keeps B, G, R, output line y from input line y in tiled_index's order, so a smaller output
// height keeps the input's first out_h lines ("Output dimensions must not be bigger than input
// ones", 3dbrew "GPU/External Registers", "Tiled to linear").
// ASSUMPTION: a smaller output height keeps the input's first lines (y = 0 .. out_h - 1 in tiled_index's order); flips if the bottom screen's picture, set this way, differs from Azahar's.
// The 2x1 downscale is "a box filter": each output channel is the mean of the two
// input pixels next to each other along the first axis. The 2x2 downscale is the box filter of
// the four input pixels (2x, 2y)..(2x + 1, 2y + 1): each of the output pixel's four bytes is the
// mean of that byte in the four, at tiled_index(x, y, in_w / 2) (3dbrew "GPU/External Registers",
// Transfer flags bits 24-25, "Tiled to tiled"). ASSUMPTION: the mean is rounded down (no page
// gives the rounding); flips if a 3DS frame shows another rounding.
// Tiled RGBA4 to linear RGBA4 moves each 16-bit pixel's two bytes unchanged (3dbrew "Framebuffer
// color formats": "non-24-bit pixels are stored as a little-endian values").
void display_transfer(const Transfer& t, const uint8_t* in, uint8_t* out) {
  if (t.flags == 0x4400) {
    for (uint32_t y = 0; y < t.out_h; ++y)
      for (uint32_t x = 0; x < t.out_w; ++x) {
        const uint8_t* s = in + 2 * size_t(tiled_index(x, y, t.in_w));
        uint8_t* o = out + 2 * (size_t(y) * t.out_w + x);
        o[0] = s[0], o[1] = s[1];
      }
    return;
  }
  if (t.flags == 0x02000020) {
    const uint32_t out_w = t.in_w / 2, out_h = t.in_h / 2;
    for (uint32_t y = 0; y < out_h; ++y)
      for (uint32_t x = 0; x < out_w; ++x) {
        uint32_t sum[4] = {0, 0, 0, 0};
        for (uint32_t dy = 0; dy < 2; ++dy)
          for (uint32_t dx = 0; dx < 2; ++dx) {
            const uint8_t* p = in + 4 * size_t(tiled_index(2 * x + dx, 2 * y + dy, t.in_w));
            for (int c = 0; c < 4; ++c) sum[c] += p[c];
          }
        uint8_t* o = out + 4 * size_t(tiled_index(x, y, out_w));
        for (int c = 0; c < 4; ++c) o[c] = uint8_t(sum[c] / 4);
      }
    return;
  }
  const bool half = (t.flags >> 24 & 3) == 1;
  const uint32_t out_w = half ? t.out_w / 2 : t.out_w;
  for (uint32_t y = 0; y < t.out_h; ++y)
    for (uint32_t x = 0; x < out_w; ++x) {
      uint8_t* o = out + (size_t(y) * out_w + x) * 3;
      const uint8_t* a = in + 4 * size_t(tiled_index(half ? 2 * x : x, y, t.in_w));
      const uint8_t* b = half ? in + 4 * size_t(tiled_index(2 * x + 1, y, t.in_w)) : a;
      for (int c = 0; c < 3; ++c) o[c] = uint8_t((a[1 + c] + b[1 + c]) / 2);
    }
}

namespace {

// The bytes one side of a TextureCopy spans: `size` bytes in lines of `width`, `gap` skipped
// after each line but the last.
uint64_t copy_span(uint32_t size, uint32_t width, uint32_t gap) {
  if (gap == 0) return size;
  const uint64_t lines = size / width, rest = size % width, line = uint64_t(width) + gap;
  return rest != 0 ? lines * line + rest : lines * line - gap;
}

}  // namespace

bool texture_copy_sizes(const TextureCopy& c, uint32_t* in_bytes, uint32_t* out_bytes) {
  const uint32_t in_w = (c.in_dim & 0xFFFF) * 16, in_gap = (c.in_dim >> 16) * 16;
  const uint32_t out_w = (c.out_dim & 0xFFFF) * 16, out_gap = (c.out_dim >> 16) * 16;
  const bool gaps = (c.flags & 4) != 0;
  if ((c.flags & ~0xCu) != 0 || (c.flags & 8) == 0 || c.size % 16 != 0 || c.size > (64u << 20))
    return false;
  if (gaps ? in_w == 0 || out_w == 0 || c.size < 192 : in_gap != 0 || out_gap != 0 || c.size < 16)
    return false;
  const uint64_t in = copy_span(c.size, in_w, in_gap), out = copy_span(c.size, out_w, out_gap);
  if (in > 0xFFFFFFFFu || out > 0xFFFFFFFFu) return false;
  *in_bytes = uint32_t(in);
  *out_bytes = uint32_t(out);
  return true;
}

// The definition goes byte by byte (transfer.h); this moves the same bytes in runs that end where
// a line ends on either side. Widths, gaps and the size are multiples of 16, so every run is.
void texture_copy(const TextureCopy& c, const uint8_t* in, uint8_t* out) {
  if ((c.flags & 4) == 0) {  // no gaps: one contiguous run
    memcpy(out, in, c.size);
    return;
  }
  const uint32_t in_w = (c.in_dim & 0xFFFF) * 16, in_gap = (c.in_dim >> 16) * 16;
  const uint32_t out_w = (c.out_dim & 0xFFFF) * 16, out_gap = (c.out_dim >> 16) * 16;
  size_t ip = 0, op = 0;                      // where the next byte is read and written
  uint32_t in_left = in_w, out_left = out_w;  // bytes to the end of the current lines
  for (uint32_t done = 0; done < c.size;) {
    uint32_t n = c.size - done;
    if (n > in_left) n = in_left;
    if (n > out_left) n = out_left;
    memcpy(out + op, in + ip, n);
    done += n, ip += n, op += n, in_left -= n, out_left -= n;
    if (in_left == 0) ip += in_gap, in_left = in_w;
    if (out_left == 0) op += out_gap, out_left = out_w;
  }
}

}  // namespace pica
