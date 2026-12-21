// DisplayTransfer (runtime/pica/transfer.h) on buffers we filled by hand: the RGBA8 to RGB8
// kinds (plain, crop, 2x1 downscale, and an output height below the input), tiled to tiled RGBA8
// to RGBA8 with the 2x2 downscale, and tiled to linear RGBA4 to RGBA4, each pixel checked against
// gbatek's own "Swizzled texture, 1 tile" table rather than pica::tiled_index, and every kind it
// refuses.
#include "pica_test.h"
#include "transfer.h"

namespace {

// "3DS Video Texture Swizzling", "Swizzled texture, 1 tile" (gbatek "3DS GPU"): memory
// position i of a tile holds the pixel y * 8 + x given here.
constexpr uint8_t kTile[64] = {
    0x00, 0x01, 0x08, 0x09, 0x02, 0x03, 0x0A, 0x0B, 0x10, 0x11, 0x18, 0x19, 0x12, 0x13, 0x1A, 0x1B,
    0x04, 0x05, 0x0C, 0x0D, 0x06, 0x07, 0x0E, 0x0F, 0x14, 0x15, 0x1C, 0x1D, 0x16, 0x17, 0x1E, 0x1F,
    0x20, 0x21, 0x28, 0x29, 0x22, 0x23, 0x2A, 0x2B, 0x30, 0x31, 0x38, 0x39, 0x32, 0x33, 0x3A, 0x3B,
    0x24, 0x25, 0x2C, 0x2D, 0x26, 0x27, 0x2E, 0x2F, 0x34, 0x35, 0x3C, 0x3D, 0x36, 0x37, 0x3E, 0x3F};

constexpr uint32_t kW = 128, kH = 16, kH2 = 32;
constexpr uint32_t kBigW = 240, kBigH = 400, kBigOutH = 320;
uint8_t in[kW * kH * 4], out[kW * kH * 3];
uint8_t in4[kW * kH * 2], out4[kW * kH * 2];
uint8_t in22[kW * kH2 * 4], out22[kW / 2 * (kH2 / 2) * 4 + 4];
uint8_t in_big[kBigW * kBigH * 4], out_big[kBigW * kBigOutH * 3 + 4];

// Input pixel (x, y): bytes A, B, G, R = 0x77, x * 4 + y, y * 3, x (all mod 256), at tile
// (x / 8, y / 8) in rows of tiles, position i in it.
void fill() {
  for (uint32_t y = 0; y < kH; ++y)
    for (uint32_t x = 0; x < kW; ++x) {
      uint32_t i = 0;
      while (kTile[i] != (y % 8) * 8 + x % 8) ++i;
      uint8_t* p = in + 4 * (((y / 8) * (kW / 8) + x / 8) * 64 + i);
      p[0] = 0x77, p[1] = uint8_t(x * 4 + y), p[2] = uint8_t(y * 3), p[3] = uint8_t(x);
    }
}

bool sizes(uint32_t in_w, uint32_t in_h, uint32_t out_w, uint32_t out_h, uint32_t flags,
           uint32_t* nin, uint32_t* nout) {
  return pica::transfer_sizes({in_w, in_h, out_w, out_h, flags}, nin, nout);
}

}  // namespace

int main() {
  fill();
  uint32_t nin = 0, nout = 0;

  // Plain: RGBA8 128x16 to RGB8 128x16; output bytes B, G, R, rows of 128 pixels.
  CHECK(sizes(kW, kH, kW, kH, 0x1000, &nin, &nout) && nin == kW * kH * 4 && nout == kW * kH * 3);
  pica::display_transfer({kW, kH, kW, kH, 0x1000}, in, out);
  for (uint32_t y = 0; y < kH; ++y)
    for (uint32_t x = 0; x < kW; ++x) {
      const uint8_t* o = out + (y * kW + x) * 3;
      CHECK(o[0] == uint8_t(x * 4 + y) && o[1] == uint8_t(y * 3) && o[2] == uint8_t(x));
    }

  // Crop (flag bit 2): the first 64 of each row's 128 pixels, rows of 64.
  memset(out, 0, sizeof out);
  CHECK(sizes(kW, kH, 64, kH, 0x1004, &nin, &nout) && nin == kW * kH * 4 && nout == 64 * kH * 3);
  pica::display_transfer({kW, kH, 64, kH, 0x1004}, in, out);
  for (uint32_t y = 0; y < kH; ++y)
    for (uint32_t x = 0; x < 64; ++x) {
      const uint8_t* o = out + (y * 64 + x) * 3;
      CHECK(o[0] == uint8_t(x * 4 + y) && o[1] == uint8_t(y * 3) && o[2] == uint8_t(x));
    }
  CHECK(out[64 * kH * 3] == 0);

  // 2x1 downscale (flags bits 24-25 = 1), dimensions in = out: the first axis halved, each
  // output pixel the mean of input pixels 2x and 2x + 1, rounded down: B the mean of two
  // bytes of the same parity, R (2x + 2x + 1) / 2 = 2x.
  memset(out, 0, sizeof out);
  CHECK(sizes(kW, kH, kW, kH, 0x01001000, &nin, &nout) && nin == kW * kH * 4 &&
        nout == 64 * kH * 3);
  pica::display_transfer({kW, kH, kW, kH, 0x01001000}, in, out);
  for (uint32_t y = 0; y < kH; ++y)
    for (uint32_t x = 0; x < 64; ++x) {
      const uint8_t* o = out + (y * 64 + x) * 3;
      const uint32_t b = uint8_t(8 * x + y) + uint8_t(8 * x + 4 + y);
      CHECK(o[0] == b / 2 && o[1] == uint8_t(y * 3) && o[2] == uint8_t(2 * x));
    }
  CHECK(out[64 * kH * 3] == 0);

  // Output height below the input height (240x400 to 240x320): accepted with or without crop
  // bit 2; the input bytes are all 240x400 RGBA8 pixels and the output the first 320 RGB8 lines.
  // An output height above the input is refused, and so is a smaller output height with the 2x1
  // downscale.
  CHECK(sizes(kBigW, kBigH, kBigW, kBigOutH, 0x1004, &nin, &nout) &&
        nin == kBigW * kBigH * 4 && nout == kBigW * kBigOutH * 3);
  CHECK(sizes(kBigW, kBigH, kBigW, kBigOutH, 0x1000, &nin, &nout) &&
        nin == kBigW * kBigH * 4 && nout == kBigW * kBigOutH * 3);
  CHECK(!sizes(kBigW, kBigH, kBigW, kBigH + 8, 0x1004, &nin, &nout));
  CHECK(!sizes(kBigW, kBigH, kBigW, kBigH + 8, 0x1000, &nin, &nout));
  CHECK(!sizes(kBigW, kBigH, kBigW, kBigOutH, 0x01001000, &nin, &nout));
  CHECK(!sizes(kBigW, kBigH, kBigW, kBigOutH, 0x01001004, &nin, &nout));
  for (uint32_t y = 0; y < kBigH; ++y)
    for (uint32_t x = 0; x < kBigW; ++x) {
      uint32_t i = 0;
      while (kTile[i] != (y % 8) * 8 + x % 8) ++i;
      uint8_t* p = in_big + 4 * (((y / 8) * (kBigW / 8) + x / 8) * 64 + i);
      p[0] = 0x77, p[1] = uint8_t(x * 4 + y), p[2] = uint8_t(y * 3), p[3] = uint8_t(x);
    }
  const uint32_t height_flags[2] = {0x1004, 0x1000};
  for (uint32_t flags : height_flags) {
    memset(out_big, 0xCC, sizeof out_big);
    pica::display_transfer({kBigW, kBigH, kBigW, kBigOutH, flags}, in_big, out_big);
    for (uint32_t y = 0; y < kBigOutH; ++y)
      for (uint32_t x = 0; x < kBigW; ++x) {
        const uint8_t* o = out_big + (y * kBigW + x) * 3;
        CHECK(o[0] == uint8_t(x * 4 + y) && o[1] == uint8_t(y * 3) && o[2] == uint8_t(x));
      }
    for (uint32_t i = kBigW * kBigOutH * 3; i < sizeof out_big; ++i) CHECK(out_big[i] == 0xCC);
  }

  // Tiled to linear RGBA4 to RGBA4 (flags 0x4400, input and output format 4): each pixel's two
  // bytes move unchanged from their 8x8 tile to the linear buffer (3dbrew GPU/External Registers,
  // "Tiled to linear", "Framebuffer color formats").
  for (uint32_t y = 0; y < kH; ++y)
    for (uint32_t x = 0; x < kW; ++x) {
      uint32_t i = 0;
      while (kTile[i] != (y % 8) * 8 + x % 8) ++i;
      uint8_t* p = in4 + 2 * (((y / 8) * (kW / 8) + x / 8) * 64 + i);
      p[0] = uint8_t(x * 13 + y * 7), p[1] = uint8_t(0xA0 ^ (x * 3 + y * 11));
    }
  memset(out4, 0xCC, sizeof out4);
  CHECK(sizes(kW, kH, kW, kH, 0x4400, &nin, &nout) && nin == kW * kH * 2 &&
        nout == kW * kH * 2);
  pica::display_transfer({kW, kH, kW, kH, 0x4400}, in4, out4);
  for (uint32_t y = 0; y < kH; ++y)
    for (uint32_t x = 0; x < kW; ++x) {
      const uint8_t* o = out4 + 2 * (y * kW + x);
      CHECK(o[0] == uint8_t(x * 13 + y * 7) && o[1] == uint8_t(0xA0 ^ (x * 3 + y * 11)));
    }

  // The 16-bit size rules: first axis a multiple of 8 pixels and >= 64, second a multiple of 8
  // and >= 16, both unchanged in the output; 72 is accepted, 56 and 8 are refused.
  CHECK(sizes(64, 16, 64, 16, 0x4400, &nin, &nout) && nin == 64 * 16 * 2 &&
        nout == 64 * 16 * 2);
  CHECK(sizes(72, 16, 72, 16, 0x4400, &nin, &nout));
  const uint32_t refused4[][5] = {
      {56, 16, 56, 16, 0x4400},     {kW, 8, kW, 8, 0x4400},       {68, 16, 68, 16, 0x4400},
      {kW, 20, kW, 20, 0x4400},     {kW, kH, 64, kH, 0x4400},     {kW, kH, kW, kH, 0x4401},
      {kW, kH, kW, kH, 0x4404},     {kW, kH, kW, kH, 0x01004400}, {kW, kH, kW, kH, 0x4500},
      {kW, kH, kW, kH, 0x5400},     {kW, kH, kW, kH, 0x2400},     {kW, kH, kW, kH, 0x0400},
      {kW, kH, kW, kH, 0x4000},     {4096, kH, 4096, kH, 0x4400}};
  for (const auto& r : refused4) CHECK(!sizes(r[0], r[1], r[2], r[3], r[4], &nin, &nout));

  // Tiled to tiled RGBA8 to RGBA8 with the 2x2 downscale (flags 0x02000020: bit 5 tiled->tiled,
  // bits 24-25 = 2, input and output format 0): each output pixel (x, y) of the 128/2 x 32/2
  // image is the mean of the four input pixels (2x, 2y)..(2x+1, 2y+1), rounded down, at
  // tiled_index(x, y, 64) of the output; input positions come from the tile table above.
  for (uint32_t y = 0; y < kH2; ++y)
    for (uint32_t x = 0; x < kW; ++x) {
      uint32_t i = 0;
      while (kTile[i] != (y % 8) * 8 + x % 8) ++i;
      uint8_t* p = in22 + 4 * (((y / 8) * (kW / 8) + x / 8) * 64 + i);
      p[0] = uint8_t(x * 7 + y * 3 + x * y + 0xA0);
      p[1] = uint8_t(x * 5 + y * 11 + x * y * 3 + 0x20);
      p[2] = uint8_t(x * 13 + y * 2 + (x * y >> 1) + 0x40);
      p[3] = uint8_t(x * 3 + y * 17 + (x * y >> 2) + 0x60);
    }
  memset(out22, 0xCC, sizeof out22);
  CHECK(sizes(kW, kH2, kW, kH2, 0x02000020, &nin, &nout) && nin == kW * kH2 * 4 &&
        nout == (kW / 2) * (kH2 / 2) * 4);
  pica::display_transfer({kW, kH2, kW, kH2, 0x02000020}, in22, out22);
  for (uint32_t y = 0; y < kH2 / 2; ++y)
    for (uint32_t x = 0; x < kW / 2; ++x) {
      uint32_t sum[4] = {0, 0, 0, 0};
      for (uint32_t dy = 0; dy < 2; ++dy)
        for (uint32_t dx = 0; dx < 2; ++dx) {
          const uint32_t ix = 2 * x + dx, iy = 2 * y + dy;
          uint32_t i = 0;
          while (kTile[i] != (iy % 8) * 8 + ix % 8) ++i;
          const uint8_t* p = in22 + 4 * (((iy / 8) * (kW / 8) + ix / 8) * 64 + i);
          for (int c = 0; c < 4; ++c) sum[c] += p[c];
        }
      uint32_t i = 0;
      while (kTile[i] != (y % 8) * 8 + x % 8) ++i;
      const uint8_t* o = out22 + 4 * (((y / 8) * (kW / 2 / 8) + x / 8) * 64 + i);
      for (int c = 0; c < 4; ++c) CHECK(o[c] == sum[c] / 4);
    }
  for (uint32_t i = (kW / 2) * (kH2 / 2) * 4; i < sizeof out22; ++i) CHECK(out22[i] == 0xCC);

  // Refused tiled-to-tiled: no downscale, 2x1, other formats, bit 16, flip, crop, unequal
  // dimensions, and sizes the page's minima and the alignment reading in
  // runtime/hle/ipc_gsp.cpp rule out.
  const uint32_t refused22[][5] = {
      {kW, kH2, kW, kH2, 0x0020},     {kW, kH2, kW, kH2, 0x01000020},
      {kW, kH2, kW, kH2, 0x02000000}, {kW, kH2, kW, kH2, 0x02000021},
      {kW, kH2, kW, kH2, 0x02000024}, {kW, kH2, kW, kH2, 0x02000120},
      {kW, kH2, kW, kH2, 0x02001020}, {kW, kH2, kW, kH2, 0x02010020},
      {32, kH2, 32, kH2, 0x02000020}, {kW, 16, kW, 16, 0x02000020},
      {80, kH2, 80, kH2, 0x02000020}, {kW, 40, kW, 40, 0x02000020},
      {kW, kH2, kW / 2, kH2 / 2, 0x02000020}, {kW, kH2, kW + 64, kH2, 0x02000020}};
  for (const auto& r : refused22) CHECK(!sizes(r[0], r[1], r[2], r[3], r[4], &nin, &nout));

  // Refused: other formats, flip, linear->tiled, TextureCopy, tiled->tiled, 32x32 blocks, 2x2 or
  // invalid downscale, crop with downscale, unequal sizes without crop, a crop that changes the
  // second axis or widens, sizes the page rules out.
  const uint32_t refused[][5] = {
      {kW, kH, kW, kH, 0x0000},     {kW, kH, kW, kH, 0x1100},     {kW, kH, kW, kH, 0x2000},
      {kW, kH, kW, kH, 0x1001},     {kW, kH, kW, kH, 0x1002},     {kW, kH, kW, kH, 0x1008},
      {kW, kH, kW, kH, 0x1020},     {kW, kH, kW, kH, 0x11000},    {kW, kH, kW, kH, 0x02001000},
      {kW, kH, kW, kH, 0x03001000}, {kW, kH, 64, kH, 0x01001004}, {kW, kH, 64, kH, 0x1000},
      {kW, kH, 64, 8, 0x1004},      {64, kH, kW, kH, 0x1004},     {48, kH, 48, kH, 0x1000},
      {72, kH, 72, kH, 0x1000},     {kW, 8, kW, 8, 0x1000},       {kW, 20, kW, 20, 0x1000},
      {96, kH, 96, kH, 0x01001000}, {4096, kH, 4096, kH, 0x1000}};
  for (const auto& r : refused) CHECK(!sizes(r[0], r[1], r[2], r[3], r[4], &nin, &nout));
  return pass("transfer");
}
