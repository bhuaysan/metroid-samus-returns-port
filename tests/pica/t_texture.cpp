// The texture decoders (runtime/pica/texture.h) on tiles and blocks built by hand from
// known pixels: the tile order is gbatek's own "Swizzled texture, 1 tile" table (not
// pica::tiled_index), an ETC1 block is written the way the Khronos text
// (https://registry.khronos.org/OpenGL/extensions/OES/OES_compressed_ETC1_RGB8_texture.txt)
// lays it out (big endian, Tables 3.17.1a-c) and stored byte-reversed as gbatek says the 3DS
// does, and the expected colours are worked out by hand from the Khronos example (base
// (231,33,24) and (198,49,24)).
#include <stdint.h>

#include "pica_test.h"
#include "texture.h"

namespace {

using pica::TexResult;

// "Swizzled texture, 1 tile" (gbatek "3DS GPU"): memory position i holds pixel y * 8 + x.
constexpr uint8_t kTile[64] = {
    0x00, 0x01, 0x08, 0x09, 0x02, 0x03, 0x0A, 0x0B, 0x10, 0x11, 0x18, 0x19, 0x12, 0x13, 0x1A, 0x1B,
    0x04, 0x05, 0x0C, 0x0D, 0x06, 0x07, 0x0E, 0x0F, 0x14, 0x15, 0x1C, 0x1D, 0x16, 0x17, 0x1E, 0x1F,
    0x20, 0x21, 0x28, 0x29, 0x22, 0x23, 0x2A, 0x2B, 0x30, 0x31, 0x38, 0x39, 0x32, 0x33, 0x3A, 0x3B,
    0x24, 0x25, 0x2C, 0x2D, 0x26, 0x27, 0x2E, 0x2F, 0x34, 0x35, 0x3C, 0x3D, 0x36, 0x37, 0x3E, 0x3F};

constexpr uint32_t kW = 16, kH = 16;  // two tiles by two
uint8_t mem[kW * kH * 4], out[kW * kH * 4];

// Memory position (in pixels) of pixel (x, y) in a kW-wide texture: tiles in rows, then kTile.
uint32_t pos(uint32_t x, uint32_t y) {
  uint32_t i = 0;
  while (kTile[i] != (y % 8) * 8 + x % 8) ++i;
  return ((y / 8) * (kW / 8) + x / 8) * 64 + i;
}

// The test pixel's raw value: x and y mixed so that no two neighbours agree.
uint32_t raw(uint32_t x, uint32_t y) { return (x * 37 + y * 11 + 5) & 0xFFFF; }

// Fills `mem` with `bytes`-wide little-endian words of raw(x, y), decodes, returns the result.
TexResult decode(uint32_t format, uint32_t bytes) {
  memset(mem, 0xEE, sizeof mem);
  for (uint32_t y = 0; y < kH; ++y)
    for (uint32_t x = 0; x < kW; ++x)
      for (uint32_t b = 0; b < bytes; ++b) mem[pos(x, y) * bytes + b] = uint8_t(raw(x, y) >> 8 * b);
  memset(out, 0x5A, sizeof out);
  return pica::texture_decode(format, kW, kH, mem, sizeof mem, out);
}

const uint8_t* px(uint32_t x, uint32_t y) { return out + 4 * (y * kW + x); }
const uint8_t* p8(uint32_t x, uint32_t y) { return out + 4 * (y * 8 + x); }  // an 8-wide result

// An ETC1 block as the Khronos text lays it out (bits 63-0 as eight big-endian bytes), returned
// byte-reversed, the way the 3DS stores it. `c` = the six colour bytes' content as the text's
// 32 bits 63-32 (the caller builds them), `msb` and `lsb` the pixel index bits a..p (bit 0 = a).
struct Block {
  uint8_t b[8];
};
Block block(uint32_t hi, uint16_t msb, uint16_t lsb) {
  const uint8_t be[8] = {uint8_t(hi >> 24), uint8_t(hi >> 16), uint8_t(hi >> 8), uint8_t(hi),
                         uint8_t(msb >> 8), uint8_t(msb),      uint8_t(lsb >> 8), uint8_t(lsb)};
  Block r;
  for (int i = 0; i < 8; ++i) r.b[i] = be[7 - i];
  return r;
}
// Table 3.17.1: colour bytes 63-40, table codewords 39-34, diffbit 33, flipbit 32.
uint32_t hi(uint32_t colours, uint32_t cw1, uint32_t cw2, bool diff, bool flip) {
  return colours << 8 | cw1 << 5 | cw2 << 2 | uint32_t(diff) << 1 | uint32_t(flip);
}
// Individual mode: R1 R2 G1 G2 B1 B2 as 4-bit values, in that order of the text's table.
uint32_t indiv(uint32_t r1, uint32_t r2, uint32_t g1, uint32_t g2, uint32_t b1, uint32_t b2) {
  return r1 << 20 | r2 << 16 | g1 << 12 | g2 << 8 | b1 << 4 | b2;
}
// Differential mode: R1' dR2 G1' dG2 B1' dB2 (5 and 3 bits; d two's complement).
uint32_t dcol(uint32_t r1, uint32_t dr, uint32_t g1, uint32_t dg, uint32_t b1, uint32_t db) {
  return r1 << 19 | (dr & 7) << 16 | g1 << 11 | (dg & 7) << 8 | b1 << 3 | (db & 7);
}

// The four test blocks. A: the Khronos example in differential mode, tables 0 and 2, pixel i
// (a = 0 .. p = 15) with the index i % 4 (msb = i/2 %2, lsb = i %2 as 00, 01, 10, 11).
//   B: individual, flipped, both tables 7, every pixel index 01 (+large).
//   C, D: plain colours, table 0, index 00 (+small).
constexpr uint16_t kMsbA = 0xCCCC, kLsbA = 0xAAAA;  // pixel i: msb = bit 1 of i, lsb = bit 0
Block blk_a() { return block(hi(dcol(28, uint32_t(-4), 4, 2, 3, 0), 0, 2, true, false), kMsbA, kLsbA); }
Block blk_b() { return block(hi(indiv(15, 0, 0, 15, 8, 0), 7, 7, false, true), 0x0000, 0xFFFF); }
Block blk_c() { return block(hi(indiv(1, 1, 2, 2, 3, 3), 0, 0, false, false), 0, 0); }
Block blk_d() { return block(hi(indiv(4, 4, 5, 5, 6, 6), 0, 0, false, false), 0, 0); }

void put(uint8_t* dst, const Block& b) { memcpy(dst, b.b, 8); }

// An 8x8 ETC1 tile's pixel (x, y) of block k is pixel (x%4)*4 + y%4 of the block (column-major).
bool same(const uint8_t* p, int r, int g, int b, int a) { return p[0] == r && p[1] == g && p[2] == b && p[3] == a; }

// Block A's colours by pixel index (y), for its two subblocks: base + (+small, +large, -small,
// -large) of table 0 (2, 8) and table 2 (9, 29), clamped.
const int s1[4][3] = {{233, 35, 26}, {239, 41, 32}, {229, 31, 22}, {223, 25, 16}};
const int s2[4][3] = {{207, 58, 33}, {227, 78, 53}, {189, 40, 15}, {169, 20, 0}};


// the ETC1 decode written the plain way, pixel by pixel from the Khronos text
// (Tables 3.17.1-3.17.3) and gbatek's tile order. `blk` is the block's 8 bytes as stored
// (byte-reversed), `alpha` the ETC1A4 word's 8 bytes
// or null; writes the 4x4 pixels of block k of a w-wide image to img. False for a differential
// colour outside 0..31.
bool etc1_reference(const uint8_t* blk, const uint8_t* alpha, uint32_t k, uint32_t w, uint8_t* img) {
  static const int kMods[8][2] = {{2, 8}, {5, 17}, {9, 29}, {13, 42}, {18, 60}, {24, 80},
                                  {33, 106}, {47, 183}};
  uint64_t b = 0, a = 0;
  for (int i = 7; i >= 0; --i) b = b << 8 | blk[i];
  if (alpha)
    for (int i = 7; i >= 0; --i) a = a << 8 | alpha[i];
  const bool flip = b >> 32 & 1, diff = b >> 33 & 1;
  const int table[2] = {int(b >> 37 & 7), int(b >> 34 & 7)};
  int base[2][3];
  for (int c = 0; c < 3; ++c) {
    const int shift = 56 - 8 * c;
    if (!diff) {
      base[0][c] = int(b >> (shift + 4) & 15) * 17;
      base[1][c] = int(b >> shift & 15) * 17;
    } else {
      const int c1 = int(b >> (shift + 3) & 31);
      int d = int(b >> shift & 7);
      if (d >= 4) d -= 8;
      if (c1 + d < 0 || c1 + d > 31) return false;
      base[0][c] = c1 << 3 | c1 >> 2;
      base[1][c] = (c1 + d) << 3 | (c1 + d) >> 2;
    }
  }
  const uint32_t tile = k / 4, in = k % 4;
  const uint32_t bx = (tile % (w / 8)) * 2 + (in & 1), by = (tile / (w / 8)) * 2 + (in >> 1);
  for (int i = 0; i < 16; ++i) {
    const int x = i >> 2, y = i & 3, sub = (flip ? y : x) >= 2;
    const int m = (b >> (16 + i) & 1 ? -1 : 1) * kMods[table[sub]][b >> i & 1];
    uint8_t* d = img + 4 * ((by * 4 + uint32_t(y)) * w + bx * 4 + uint32_t(x));
    for (int c = 0; c < 3; ++c) {
      const int v = base[sub][c] + m;
      d[c] = uint8_t(v < 0 ? 0 : v > 255 ? 255 : v);
    }
    d[3] = alpha ? uint8_t((a >> (4 * i) & 15) * 17) : 255;
  }
  return true;
}

}  // namespace

int main() {
  // RGBA8: bytes A, B, G, R in memory.
  {
    memset(mem, 0xEE, sizeof mem);
    for (uint32_t y = 0; y < kH; ++y)
      for (uint32_t x = 0; x < kW; ++x) {
        uint8_t* p = mem + 4 * pos(x, y);
        p[0] = uint8_t(x + 1), p[1] = uint8_t(y + 2), p[2] = uint8_t(x * y), p[3] = uint8_t(x + y);
      }
    CHECK(pica::texture_decode(pica::kTexRGBA8, kW, kH, mem, sizeof mem, out) == TexResult::kOk);
    for (uint32_t y = 0; y < kH; ++y)
      for (uint32_t x = 0; x < kW; ++x)
        CHECK(same(px(x, y), int((x + y) & 255), int((x * y) & 255), y + 2, x + 1));
  }
  // RGB8: bytes B, G, R.
  {
    memset(mem, 0xEE, sizeof mem);
    for (uint32_t y = 0; y < kH; ++y)
      for (uint32_t x = 0; x < kW; ++x) {
        uint8_t* p = mem + 3 * pos(x, y);
        p[0] = uint8_t(x + 1), p[1] = uint8_t(y + 2), p[2] = uint8_t(x * 3 + y);
      }
    CHECK(pica::texture_decode(pica::kTexRGB8, kW, kH, mem, sizeof mem, out) == TexResult::kOk);
    for (uint32_t y = 0; y < kH; ++y)
      for (uint32_t x = 0; x < kW; ++x)
        CHECK(same(px(x, y), int((x * 3 + y) & 255), y + 2, x + 1, 255));
  }
  // RGBA4: R in bits 15-12, A in 0-3, each x 0x11.
  CHECK(decode(pica::kTexRGBA4, 2) == TexResult::kOk);
  for (uint32_t y = 0; y < kH; ++y)
    for (uint32_t x = 0; x < kW; ++x) {
      const uint32_t v = raw(x, y);
      CHECK(same(px(x, y), int(v >> 12) * 17, int(v >> 8 & 15) * 17, int(v >> 4 & 15) * 17,
                 int(v & 15) * 17));
    }
  // RGB565: 5 and 6 bits widened by replicating the top bits, alpha FF.
  CHECK(decode(pica::kTexRGB565, 2) == TexResult::kOk);
  for (uint32_t y = 0; y < kH; ++y)
    for (uint32_t x = 0; x < kW; ++x) {
      const uint32_t v = raw(x, y), r = v >> 11, g = v >> 5 & 63, b = v & 31;
      CHECK(same(px(x, y), int(r << 3 | r >> 2), int(g << 2 | g >> 4), int(b << 3 | b >> 2), 255));
    }
  // The widening's ends: 0 stays 0, all ones becomes FF (a mutant that shifts only fails here).
  {
    memset(mem, 0, sizeof mem);
    mem[2 * pos(1, 0)] = 0xFF, mem[2 * pos(1, 0) + 1] = 0xFF;
    CHECK(pica::texture_decode(pica::kTexRGB565, kW, kH, mem, sizeof mem, out) == TexResult::kOk);
    CHECK(same(px(1, 0), 255, 255, 255, 255) && same(px(0, 0), 0, 0, 0, 255));
  }
  // IA8: alpha in the low byte, intensity in the high one. I8: grey, alpha FF. A8: black.
  CHECK(decode(pica::kTexIA8, 2) == TexResult::kOk);
  for (uint32_t y = 0; y < kH; ++y)
    for (uint32_t x = 0; x < kW; ++x) {
      const int v = int(raw(x, y));
      CHECK(same(px(x, y), v >> 8, v >> 8, v >> 8, v & 255));
    }
  CHECK(decode(pica::kTexI8, 1) == TexResult::kOk);
  for (uint32_t y = 0; y < kH; ++y)
    for (uint32_t x = 0; x < kW; ++x) {
      const int v = int(raw(x, y) & 255);
      CHECK(same(px(x, y), v, v, v, 255));
    }
  CHECK(decode(pica::kTexA8, 1) == TexResult::kOk);
  for (uint32_t y = 0; y < kH; ++y)
    for (uint32_t x = 0; x < kW; ++x) CHECK(same(px(x, y), 0, 0, 0, int(raw(x, y) & 255)));
  // IA4: one byte a pixel, grey from bits 4-7 and alpha from bits 0-3, each x 0x11
  // (gbatek's "LA44": colour "Bit7-4", alpha "Bit3-0").
  CHECK(pica::texture_bytes(pica::kTexIA4, kW, kH) == kW * kH);
  CHECK(decode(pica::kTexIA4, 1) == TexResult::kOk);
  for (uint32_t y = 0; y < kH; ++y)
    for (uint32_t x = 0; x < kW; ++x) {
      const int v = int(raw(x, y) & 255);
      CHECK(same(px(x, y), (v >> 4) * 17, (v >> 4) * 17, (v >> 4) * 17, (v & 15) * 17));
    }
  // The ends of the widening, and the nibbles apart: 0xF0 is white and clear, 0x0F black, opaque.
  {
    memset(mem, 0, sizeof mem);
    mem[pos(1, 0)] = 0xF0, mem[pos(2, 0)] = 0x0F;
    CHECK(pica::texture_decode(pica::kTexIA4, kW, kH, mem, kW * kH, out) == TexResult::kOk);
    CHECK(same(px(0, 0), 0, 0, 0, 0) && same(px(1, 0), 255, 255, 255, 0) &&
          same(px(2, 0), 0, 0, 0, 255));
    memset(out, 0x5A, sizeof out);
    CHECK(pica::texture_decode(pica::kTexIA4, kW, kH, mem, kW * kH - 1, out) == TexResult::kBadSize);
    CHECK(out[0] == 0x5A);
  }
  // RGBA5551: R bits 15-11, G 10-6, B 5-1, A bit 0 (gbatek), 5 bits widened as
  // RGB565's, the alpha bit 0 or FF; raw(x, y) is odd or even by x, so both alphas occur.
  CHECK(pica::texture_bytes(pica::kTexRGBA5551, kW, kH) == kW * kH * 2);
  CHECK(decode(pica::kTexRGBA5551, 2) == TexResult::kOk);
  for (uint32_t y = 0; y < kH; ++y)
    for (uint32_t x = 0; x < kW; ++x) {
      const uint32_t v = raw(x, y), r = v >> 11, g = v >> 6 & 31, b = v >> 1 & 31;
      CHECK(same(px(x, y), int(r << 3 | r >> 2), int(g << 3 | g >> 2), int(b << 3 | b >> 2),
                 (v & 1) ? 255 : 0));
    }
  {  // The channels apart: only R's top bit, only G's low bit, only B's low bit, only A.
    memset(mem, 0, sizeof mem);
    const uint16_t w[4] = {0x8000, 0x0040, 0x0002, 0x0001};
    for (uint32_t k = 0; k < 4; ++k)
      mem[2 * pos(k, 0)] = uint8_t(w[k]), mem[2 * pos(k, 0) + 1] = uint8_t(w[k] >> 8);
    CHECK(pica::texture_decode(pica::kTexRGBA5551, kW, kH, mem, sizeof mem, out) == TexResult::kOk);
    CHECK(same(px(0, 0), 132, 0, 0, 0) && same(px(1, 0), 0, 8, 0, 0) &&
          same(px(2, 0), 0, 0, 8, 0) && same(px(3, 0), 0, 0, 0, 255));
  }
  // HILO8: R from bits 15-8 (the second byte), G from bits 7-0, B 00, A FF (gbatek).
  CHECK(pica::texture_bytes(pica::kTexHILO8, kW, kH) == kW * kH * 2);
  CHECK(decode(pica::kTexHILO8, 2) == TexResult::kOk);
  for (uint32_t y = 0; y < kH; ++y)
    for (uint32_t x = 0; x < kW; ++x) {
      const int v = int(raw(x, y));
      CHECK(same(px(x, y), v >> 8, v & 255, 0, 255));
    }
  // I4 (gbatek's "L4"): two pixels to a byte in A4's order, grey from the 4
  // bits x 0x11, alpha FF.
  {
    memset(mem, 0xEE, sizeof mem);
    for (uint32_t y = 0; y < kH; ++y)
      for (uint32_t x = 0; x < kW; ++x) {
        const uint32_t i = pos(x, y);
        uint8_t& b = mem[i / 2];
        b = uint8_t(i % 2 ? (b & 0x0F) | (raw(x, y) & 15) << 4 : (b & 0xF0) | (raw(x, y) & 15));
      }
    memset(out, 0x5A, sizeof out);
    CHECK(pica::texture_bytes(pica::kTexI4, kW, kH) == kW * kH / 2);
    CHECK(pica::texture_decode(pica::kTexI4, kW, kH, mem, kW * kH / 2, out) == TexResult::kOk);
    for (uint32_t y = 0; y < kH; ++y)
      for (uint32_t x = 0; x < kW; ++x) {
        const int v = int(raw(x, y) & 15) * 17;
        CHECK(same(px(x, y), v, v, v, 255));
      }
    memset(mem, 0, sizeof mem);
    mem[0] = 0xF0;
    CHECK(pica::texture_decode(pica::kTexI4, kW, kH, mem, kW * kH / 2, out) == TexResult::kOk);
    CHECK(same(px(0, 0), 0, 0, 0, 255) && same(px(1, 0), 255, 255, 255, 255));
    CHECK(pica::texture_decode(pica::kTexI4, kW, kH, mem, kW * kH / 2 - 1, out) ==
          TexResult::kBadSize);
  }
  // A4: two pixels to a byte in the tile order, the even memory position in bits
  // 0-3 and the odd one in bits 4-7; black, the 4 bits x 0x11 as alpha. Pixel (x, y) at
  // memory position pos(x, y) holds raw(x, y) & 15, so a byte's two nibbles always differ.
  {
    memset(mem, 0xEE, sizeof mem);
    for (uint32_t y = 0; y < kH; ++y)
      for (uint32_t x = 0; x < kW; ++x) {
        const uint32_t i = pos(x, y);
        uint8_t& b = mem[i / 2];
        b = uint8_t(i % 2 ? (b & 0x0F) | (raw(x, y) & 15) << 4 : (b & 0xF0) | (raw(x, y) & 15));
      }
    memset(out, 0x5A, sizeof out);
    CHECK(pica::texture_bytes(pica::kTexA4, kW, kH) == kW * kH / 2);
    CHECK(pica::texture_decode(pica::kTexA4, kW, kH, mem, kW * kH / 2, out) == TexResult::kOk);
    for (uint32_t y = 0; y < kH; ++y)
      for (uint32_t x = 0; x < kW; ++x) CHECK(same(px(x, y), 0, 0, 0, int(raw(x, y) & 15) * 17));
    // The ends of the widening, and pixels (0, 0) and (1, 0) sharing memory byte 0.
    memset(mem, 0, sizeof mem);
    mem[0] = 0xF0;
    CHECK(pica::texture_decode(pica::kTexA4, kW, kH, mem, kW * kH / 2, out) == TexResult::kOk);
    CHECK(same(px(0, 0), 0, 0, 0, 0) && same(px(1, 0), 0, 0, 0, 255));
    CHECK(pica::texture_decode(pica::kTexA4, kW, kH, mem, kW * kH / 2 - 1, out) ==
          TexResult::kBadSize);
  }

  // ETC1, 16 x 8 (two tiles, eight blocks): tile 0 = A B C D (Z order: A top left, B top right,
  // C bottom left, D bottom right), tile 1 = D C B A.
  {
    uint8_t etc[8 * 8];
    const Block order[8] = {blk_a(), blk_b(), blk_c(), blk_d(), blk_d(), blk_c(), blk_b(), blk_a()};
    for (int k = 0; k < 8; ++k) put(etc + 8 * k, order[k]);
    memset(out, 0x5A, sizeof out);
    CHECK(pica::texture_decode(pica::kTexETC1, 16, 8, etc, sizeof etc, out) == TexResult::kOk);
    // Block A at (0..3, 0..3): flip 0, so x < 2 is subblock 1 (base (231,33,24), table 0 =
    // 2, 8) and x >= 2 subblock 2 (base (198,49,24), table 2 = 9, 29). Pixel (x, y) is pixel
    // x * 4 + y; its index is that number % 4: 0 -> +small, 1 -> +large, 2 -> -small, 3 -> -large.
    for (int x = 0; x < 4; ++x)
      for (int y = 0; y < 4; ++y) {
        const int* e = (x < 2 ? s1 : s2)[y];  // pixel x*4+y has index y (4 divides the step)
        CHECK(same(px(x, y), e[0], e[1], e[2], 255));
      }
    // Block B at (4..7, 0..3): individual (255,0,136) and (0,255,0), flip 1 so y < 2 is the first,
    // all +183 (clamped).
    for (int x = 4; x < 8; ++x)
      for (int y = 0; y < 4; ++y)
        CHECK(y < 2 ? same(px(x, y), 255, 183, 255, 255) : same(px(x, y), 183, 255, 183, 255));
    // Blocks C and D: (17,34,51) + 2 and (68,85,102) + 2, below and right of A and B.
    CHECK(same(px(0, 4), 19, 36, 53, 255) && same(px(3, 7), 19, 36, 53, 255));
    CHECK(same(px(4, 4), 70, 87, 104, 255) && same(px(7, 7), 70, 87, 104, 255));
    // Tile 1 (x 8-15): D, C / B, A: its first block is D, its last (bottom right) is A.
    CHECK(same(px(8, 0), 70, 87, 104, 255) && same(px(12, 0), 19, 36, 53, 255));
    CHECK(same(px(8, 4), 255, 183, 255, 255) && same(px(12, 4), 233, 35, 26, 255));
    CHECK(same(px(15, 7), 169, 20, 0, 255));  // A's pixel (3, 3): index 3, -29, blue clamped
  }
  // ETC1A4, 8 x 8: the same blocks, each behind an alpha word whose pixel i holds the nibble i.
  {
    uint8_t etc[4 * 16];
    const Block order[4] = {blk_a(), blk_b(), blk_c(), blk_d()};
    for (int k = 0; k < 4; ++k) {
      for (int i = 0; i < 8; ++i) etc[16 * k + i] = uint8_t((2 * i) | (2 * i + 1) << 4);
      put(etc + 16 * k + 8, order[k]);
    }
    memset(out, 0x5A, sizeof out);
    CHECK(pica::texture_decode(pica::kTexETC1A4, 8, 8, etc, sizeof etc, out) == TexResult::kOk);
    for (int x = 0; x < 4; ++x)
      for (int y = 0; y < 4; ++y) {
        const int a = (x * 4 + y) * 17;  // nibble = pixel number, widened x 0x11
        CHECK(p8(x, y)[3] == a && p8(x + 4, y)[3] == a && p8(x, y + 4)[3] == a);
        CHECK(p8(x, y)[0] == (x < 2 ? s1 : s2)[y][0]);
      }
    CHECK(p8(0, 4)[0] == 19 && p8(4, 4)[0] == 70);
  }

  // What is refused, and that nothing is written then.
  {
    memset(mem, 0, sizeof mem);
    const uint32_t not_handled[] = {14, 15, 99};
    for (uint32_t f : not_handled) {
      memset(out, 0x5A, sizeof out);
      CHECK(pica::texture_decode(f, 8, 8, mem, sizeof mem, out) == TexResult::kNotHandled);
      CHECK(out[0] == 0x5A && out[8 * 8 * 4 - 1] == 0x5A);
      CHECK(pica::texture_bytes(f, 8, 8) == 0);
    }
    CHECK(pica::texture_decode(pica::kTexI8, 12, 8, mem, sizeof mem, out) == TexResult::kBadSize);
    CHECK(pica::texture_decode(pica::kTexI8, 0, 8, mem, sizeof mem, out) == TexResult::kBadSize);
    CHECK(pica::texture_decode(pica::kTexI8, 2048, 8, mem, sizeof mem, out) == TexResult::kBadSize);
    CHECK(pica::texture_decode(pica::kTexI8, 8, 8, mem, 63, out) == TexResult::kBadSize);
    CHECK(pica::texture_decode(pica::kTexETC1, 8, 8, mem, 31, out) == TexResult::kBadSize);
    CHECK(pica::texture_bytes(pica::kTexETC1, 8, 8) == 32 && pica::texture_bytes(pica::kTexETC1A4, 8, 8) == 64);
    CHECK(pica::texture_bytes(pica::kTexRGBA8, 8, 8) == 256 && pica::texture_bytes(pica::kTexRGB8, 8, 8) == 192);
    // A differential colour under 0: R1' = 0 with dR2 = -1. The second of four blocks is bad;
    // `out` stays as it was.
    uint8_t etc[32];
    put(etc, blk_c()), put(etc + 8, block(hi(dcol(0, uint32_t(-1), 4, 0, 3, 0), 0, 0, true, false), 0, 0));
    put(etc + 16, blk_c()), put(etc + 24, blk_c());
    memset(out, 0x5A, sizeof out);
    CHECK(pica::texture_decode(pica::kTexETC1, 8, 8, etc, sizeof etc, out) == TexResult::kBadBlock);
    CHECK(out[0] == 0x5A && out[8 * 8 * 4 - 1] == 0x5A);
    // Over 31: R1' = 31 with dR2 = +1.
    put(etc + 8, block(hi(dcol(31, 1, 4, 0, 3, 0), 0, 0, true, false), 0, 0));
    CHECK(pica::texture_decode(pica::kTexETC1, 8, 8, etc, sizeof etc, out) == TexResult::kBadBlock);
  }
  // Table 6 (33, 106) on base (17,34,51), all pixels one index: -33, -106, +106, +33 (the first
  // two clamp at 0, the pair is the table's 7th entry).
  {
    uint8_t etc[32];
    const uint32_t h6 = hi(indiv(1, 1, 2, 2, 3, 3), 6, 6, false, false);
    put(etc, block(h6, 0xFFFF, 0x0000)), put(etc + 8, block(h6, 0xFFFF, 0xFFFF));
    put(etc + 16, block(h6, 0x0000, 0xFFFF)), put(etc + 24, block(h6, 0x0000, 0x0000));
    memset(out, 0x5A, sizeof out);
    CHECK(pica::texture_decode(pica::kTexETC1, 8, 8, etc, sizeof etc, out) == TexResult::kOk);
    CHECK(same(p8(0, 0), 0, 1, 18, 255) && same(p8(4, 0), 0, 0, 0, 255));
    CHECK(same(p8(0, 4), 123, 140, 157, 255) && same(p8(4, 4), 50, 67, 84, 255));
  }
  // More refusals: height not a multiple of 8, width above the bound, a bad block that is the
  // last of eight.
  {
    memset(mem, 0, sizeof mem);
    CHECK(pica::texture_decode(pica::kTexI8, 8, 12, mem, sizeof mem, out) == TexResult::kBadSize);
    CHECK(pica::texture_decode(pica::kTexI8, 1032, 8, mem, sizeof mem, out) == TexResult::kBadSize);
    CHECK(pica::texture_bytes(pica::kTexI8, 1024, 8) == 8192 && pica::texture_bytes(pica::kTexI8, 1032, 8) == 0);
    uint8_t etc[64];
    for (int k = 0; k < 7; ++k) put(etc + 8 * k, blk_c());
    put(etc + 56, block(hi(dcol(0, uint32_t(-1), 4, 0, 3, 0), 0, 0, true, false), 0, 0));
    memset(out, 0x5A, sizeof out);
    CHECK(pica::texture_decode(pica::kTexETC1, 16, 8, etc, sizeof etc, out) == TexResult::kBadBlock);
    CHECK(out[0] == 0x5A && out[16 * 8 * 4 - 1] == 0x5A);
  }
  // random ETC1 and ETC1A4 images, 32 x 24 (twelve tiles) and 8 x 8, decoded as the
  // plain pixel-by-pixel reference does, every byte compared. Blocks whose differential colour
  // leaves 0..31 are made individual (the diff bit cleared) so that the image is accepted; both
  // modes, both flips, all tables and indices occur. Then one block is made bad again: refused,
  // nothing written.
  {
    static uint8_t src[32 * 24], got[32 * 24 * 4], want[32 * 24 * 4];
    uint32_t seed = 157;
    auto next = [&seed]() { return seed = seed * 1664525u + 1013904223u; };
    const uint32_t sizes[2][2] = {{32, 24}, {8, 8}};
    for (int round = 0; round < 200; ++round)
      for (const auto& wh : sizes)
        for (int with_alpha = 0; with_alpha < 2; ++with_alpha) {
          const uint32_t w = wh[0], h = wh[1], blocks = w * h / 16, step = with_alpha ? 16 : 8;
          for (uint32_t i = 0; i < blocks * step; ++i) src[i] = uint8_t(next() >> 24);
          memset(want, 0x5A, sizeof want);
          for (uint32_t k = 0; k < blocks; ++k) {
            uint8_t* blk = src + k * step + (with_alpha ? 8 : 0);
            if (!etc1_reference(blk, with_alpha ? src + k * step : nullptr, k, w, want)) {
              blk[4] &= uint8_t(~2u);  // byte 4 holds bits 39-32: the diff bit off
              CHECK(etc1_reference(blk, with_alpha ? src + k * step : nullptr, k, w, want));
            }
          }
          memset(got, 0x5A, sizeof got);
          const uint32_t format = with_alpha ? pica::kTexETC1A4 : pica::kTexETC1;
          CHECK(pica::texture_decode(format, w, h, src, blocks * step, got) == TexResult::kOk);
          CHECK(memcmp(got, want, size_t(w) * h * 4) == 0);
          // R1' = 31 with dR2 = +1 in the last block: the whole image refused, `got` untouched.
          uint8_t* last = src + (blocks - 1) * step + (with_alpha ? 8 : 0);
          last[7] = uint8_t(31 << 3 | 1), last[4] |= 2;
          memset(got, 0x5A, sizeof got);
          CHECK(pica::texture_decode(format, w, h, src, blocks * step, got) == TexResult::kBadBlock);
          CHECK(got[0] == 0x5A && got[size_t(w) * h * 4 - 1] == 0x5A);
        }
  }
  return pass("texture");
}
