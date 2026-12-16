// ETC1 texture blocks and the texture formats (texture.h). Khronos
// "OES_compressed_ETC1_RGB8_texture" is saved at
// https://registry.khronos.org/OpenGL/extensions/OES/OES_compressed_ETC1_RGB8_texture.txt.
#include "texture.h"

#include <string.h>

#include "pica.h"

namespace pica {

namespace {

constexpr uint32_t kMaxDim = 1024;  // the texture units' largest side

// ETC1's intensity modifier pairs (small, large), Khronos Table 3.17.2 / gbatek's offset table.
constexpr int kMod[8][2] = {{2, 8}, {5, 17}, {9, 29}, {13, 42}, {18, 60}, {24, 80}, {33, 106},
                            {47, 183}};

uint8_t clamp8(int v) { return uint8_t(v < 0 ? 0 : v > 255 ? 255 : v); }
uint8_t ext4(uint32_t v) { return uint8_t(v * 0x11); }
uint8_t ext5(uint32_t v) { return uint8_t(v << 3 | v >> 2); }
uint8_t ext6(uint32_t v) { return uint8_t(v << 2 | v >> 4); }

// ETC1: a block is decoded once, straight into the image. Its two subblocks' four colours each
// are made first (the base colour plus each of the table's four modifiers, clamped), then every
// pixel takes one of them by its two index bits (t_texture's etc1_reference compares it on
// random blocks).

// The 64 bits as a little-endian word (gbatek "ETC1" numbers its bits, the Khronos text the same
// bits of its big-endian word).
uint64_t le64(const uint8_t* p) {
  uint64_t v;
  // ASSUMPTION: the host and PICA bytes are little-endian; flips if built on a big-endian host.
  memcpy(&v, p, 8);
  return v;
}

// False for a differential colour outside 0..31 (undefined on the page): a block decode refuses.
bool etc1_ok(uint64_t b) {
  if (!(b >> 33 & 1)) return true;
  for (int c = 0; c < 3; ++c) {
    const int shift = 56 - 8 * c;  // red 56-63, green 48-55, blue 40-47
    const int c1 = int(b >> (shift + 3) & 31);
    int d = int(b >> shift & 7);
    if (d >= 4) d -= 8;
    if (c1 + d < 0 || c1 + d > 31) return false;
  }
  return true;
}

// The block's colours: palette[sub][neg * 2 + large] as RGBA words (R in the low byte), alpha 0.
// etc1_ok(b) holds.
void etc1_palette(uint64_t b, uint32_t palette[2][4]) {
  const bool diff = b >> 33 & 1;
  const uint32_t table[2] = {uint32_t(b >> 37 & 7), uint32_t(b >> 34 & 7)};
  int base[2][3];  // R, G, B of the two subblocks
  for (int c = 0; c < 3; ++c) {
    const int shift = 56 - 8 * c;
    if (!diff) {
      base[0][c] = ext4(uint32_t(b >> (shift + 4) & 15));
      base[1][c] = ext4(uint32_t(b >> shift & 15));
    } else {
      const int c1 = int(b >> (shift + 3) & 31);
      int d = int(b >> shift & 7);
      if (d >= 4) d -= 8;
      base[0][c] = ext5(uint32_t(c1));
      base[1][c] = ext5(uint32_t(c1 + d));
    }
  }
  for (int sub = 0; sub < 2; ++sub)
    for (int k = 0; k < 4; ++k) {  // k = neg * 2 + large
      const int m = (k & 2 ? -1 : 1) * kMod[table[sub]][k & 1];
      palette[sub][k] = uint32_t(clamp8(base[sub][0] + m)) |
                        uint32_t(clamp8(base[sub][1] + m)) << 8 |
                        uint32_t(clamp8(base[sub][2] + m)) << 16;
    }
}

// Decodes block b to the 4x4 pixels at `dst` (rows `stride` bytes apart). Pixel i = x * 4 + y
// of the block takes index bits i (large) and 16 + i (negative); its subblock is the second
// when x (y with the flip bit) is 2 or 3. `alpha`: the ETC1A4 word, pixel i's alpha in bits
// 4i..4i+3, or 0 with `opaque` for ETC1 (alpha FF).
void etc1_put(uint64_t b, uint64_t alpha, bool opaque, uint8_t* dst, size_t stride) {
  uint32_t palette[2][4];
  etc1_palette(b, palette);
  const bool flip = b >> 32 & 1;
  for (int y = 0; y < 4; ++y) {
    uint32_t row[4];
    for (int x = 0; x < 4; ++x) {
      const int i = x * 4 + y;
      const int sub = (flip ? y : x) >= 2 ? 1 : 0;
      const uint32_t k = uint32_t(b >> (16 + i) & 1) << 1 | uint32_t(b >> i & 1);
      const uint32_t a = opaque ? 255 : ext4(uint32_t(alpha >> (4 * i) & 15));
      row[x] = palette[sub][k] | a << 24;
    }
    memcpy(dst + size_t(y) * stride, row, sizeof row);  // R, G, B, A in memory (little endian)
  }
}

}  // namespace

size_t texture_bytes(uint32_t format, uint32_t w, uint32_t h) {
  if (w == 0 || h == 0 || w % 8 || h % 8 || w > kMaxDim || h > kMaxDim) return 0;
  const size_t px = size_t(w) * h;
  switch (format) {
    case kTexRGBA8: return px * 4;
    case kTexRGB8: return px * 3;
    case kTexRGBA5551: case kTexRGBA4: case kTexRGB565: case kTexIA8: case kTexHILO8:
      return px * 2;
    case kTexI8: case kTexA8: case kTexIA4: case kTexETC1A4: return px;
    case kTexETC1: case kTexA4: case kTexI4: return px / 2;
    default: return 0;
  }
}

TexResult texture_decode(uint32_t format, uint32_t w, uint32_t h, const uint8_t* src,
                         size_t src_len, uint8_t* dst) {
  if (format > kTexETC1A4) return TexResult::kNotHandled;
  const size_t need = texture_bytes(format, w, h);
  if (need == 0 || src_len < need) return TexResult::kBadSize;

  if (format == kTexETC1 || format == kTexETC1A4) {
    const bool with_alpha = format == kTexETC1A4;
    const size_t blocks = size_t(w / 4) * (h / 4), step = with_alpha ? 16 : 8;
    for (size_t k = 0; k < blocks; ++k)  // a bad block anywhere: nothing is written
      if (!etc1_ok(le64(src + k * step + (with_alpha ? 8 : 0)))) return TexResult::kBadBlock;
    for (size_t k = 0; k < blocks; ++k) {
      // Four blocks to a tile in the order of a tile's pixels, tiles in rows (gbatek); an
      // ETC1A4 block is its alpha word, then the colour block.
      const uint32_t tile = uint32_t(k / 4), in = uint32_t(k % 4);
      const uint32_t bx = (tile % (w / 8)) * 2 + (in & 1), by = (tile / (w / 8)) * 2 + (in >> 1);
      const uint8_t* s = src + k * step;
      const uint64_t alpha = with_alpha ? le64(s) : 0;
      etc1_put(le64(s + (with_alpha ? 8 : 0)), alpha, !with_alpha,
               dst + 4 * (size_t(by) * 4 * w + bx * 4), size_t(w) * 4);
    }
    return TexResult::kOk;
  }

  for (uint32_t y = 0; y < h; ++y)
    for (uint32_t x = 0; x < w; ++x) {
      const size_t i = tiled_index(x, y, w);
      uint8_t* d = dst + 4 * (size_t(y) * w + x);
      switch (format) {
        case kTexRGBA8: {
          const uint8_t* p = src + 4 * i;
          d[0] = p[3], d[1] = p[2], d[2] = p[1], d[3] = p[0];
          break;
        }
        case kTexRGB8: {
          const uint8_t* p = src + 3 * i;
          d[0] = p[2], d[1] = p[1], d[2] = p[0], d[3] = 255;
          break;
        }
        case kTexRGBA4: {
          const uint32_t v = src[2 * i] | src[2 * i + 1] << 8;
          d[0] = ext4(v >> 12), d[1] = ext4(v >> 8 & 15), d[2] = ext4(v >> 4 & 15);
          d[3] = ext4(v & 15);
          break;
        }
        case kTexRGBA5551: {  // R bits 15-11, G 10-6, B 5-1, A bit 0 (gbatek); 1 bit -> 0 or FF
          const uint32_t v = src[2 * i] | src[2 * i + 1] << 8;
          d[0] = ext5(v >> 11), d[1] = ext5(v >> 6 & 31), d[2] = ext5(v >> 1 & 31);
          d[3] = (v & 1) ? 255 : 0;
          break;
        }
        case kTexHILO8: {  // R bits 15-8, G bits 7-0, B 00h, A FFh (gbatek's "HILO88")
          d[0] = src[2 * i + 1], d[1] = src[2 * i], d[2] = 0, d[3] = 255;
          break;
        }
        case kTexRGB565: {
          const uint32_t v = src[2 * i] | src[2 * i + 1] << 8;
          d[0] = ext5(v >> 11), d[1] = ext6(v >> 5 & 63), d[2] = ext5(v & 31), d[3] = 255;
          break;
        }
        case kTexIA8:  // alpha in the low byte, intensity in the high one
          d[0] = d[1] = d[2] = src[2 * i + 1], d[3] = src[2 * i];
          break;
        case kTexI8: d[0] = d[1] = d[2] = src[i], d[3] = 255; break;
        case kTexIA4:  // one pixel to a byte: intensity in bits 4-7, alpha in bits 0-3 (gbatek)
          d[0] = d[1] = d[2] = ext4(uint32_t(src[i] >> 4)), d[3] = ext4(uint32_t(src[i] & 15));
          break;
        case kTexI4:  // gbatek's "L4": grey from the 4 bits, alpha FF; A4's nibble order
          d[0] = d[1] = d[2] = ext4(uint32_t(src[i / 2] >> (i & 1) * 4 & 15)), d[3] = 255;
          break;
        case kTexA4:  // two pixels to a byte, the even one in bits 0-3
          d[0] = d[1] = d[2] = 0, d[3] = ext4(uint32_t(src[i / 2] >> (i & 1) * 4 & 15));
          break;
        default: d[0] = d[1] = d[2] = 0, d[3] = src[i]; break;  // A8
      }
    }
  return TexResult::kOk;
}

}  // namespace pica
