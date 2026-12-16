// TextureCopy (runtime/pica/transfer.h) on buffers we filled by hand: a copy with gaps whose input
// and output lines differ and whose last input line is cut, checked byte by byte against the
// pages' rule and at offsets worked out by hand; a contiguous copy; large sizes; and
// every kind it refuses. Pages: 3dbrew "GSP Shared Memory"
// (https://www.3dbrew.org/wiki/GSP_Shared_Memory, "TextureCopy"), 3dbrew "GPU/External
// Registers" (https://www.3dbrew.org/wiki/GPU/External_Registers, "TextureCopy": widths and
// gaps in 16-byte units, "Gaps do not count towards the total size").
#include "pica_test.h"
#include "transfer.h"

namespace {

constexpr uint8_t kGapIn = 0xEE, kUntouched = 0x5A;
uint8_t in[0x1000], out[0x1000];

bool sizes(uint32_t size, uint32_t in_dim, uint32_t out_dim, uint32_t flags, uint32_t* nin,
           uint32_t* nout) {
  return pica::texture_copy_sizes({size, in_dim, out_dim, flags}, nin, nout);
}

}  // namespace

int main() {
  uint32_t nin = 0, nout = 0;

  // With gaps (flags 0xC): input lines of 5 units (0x50 bytes), gap 1 (0x10); output lines of 4
  // (0x40), gap 2 (0x20); 0x300 bytes: 9.6 input lines (the last cut at 0x30), 12 output lines.
  // Input byte k of the copy is k % 200 + 1 (never kGapIn), its gaps kGapIn.
  const pica::TextureCopy gap = {0x300, 1u << 16 | 5, 2u << 16 | 4, 0xC};
  CHECK(sizes(gap.size, gap.in_dim, gap.out_dim, gap.flags, &nin, &nout));
  CHECK(nin == 9 * 0x60 + 0x30 && nout == 12 * 0x60 - 0x20);
  memset(in, kGapIn, sizeof in);
  for (uint32_t k = 0; k < 0x300; ++k) in[(k / 0x50) * 0x60 + k % 0x50] = uint8_t(k % 200 + 1);
  memset(out, kUntouched, sizeof out);
  pica::texture_copy(gap, in, out);
  for (uint32_t k = 0; k < 0x300; ++k) CHECK(out[(k / 0x40) * 0x60 + k % 0x40] == k % 200 + 1);
  // By hand: copy byte 0x50 (input line 1 starts at 0x60) lands in output line 1 at 0x10, 0x70;
  // the last, 0x2FF (input 9 * 0x60 + 0x2F), at output line 11's 0x3F, 0x45F.
  CHECK(out[0x70] == in[0x60] && in[0x60] == 0x50 % 200 + 1);
  CHECK(out[0x45F] == in[0x38F] && in[0x38F] == 0x2FF % 200 + 1);
  for (uint32_t line = 0; line < 11; ++line)  // the output's gaps are kept
    for (uint32_t i = 0x40; i < 0x60; ++i) CHECK(out[line * 0x60 + i] == kUntouched);
  for (uint32_t i = 0x460; i < sizeof out; ++i) CHECK(out[i] == kUntouched);
  for (uint32_t i = 0; i < 0x460; ++i) CHECK(out[i] != kGapIn);  // no input gap was read

  // Contiguous (flags 8): widths are given, gaps 0; the bytes as they are.
  const pica::TextureCopy flat = {0x40, 5, 4, 0x8};
  CHECK(sizes(flat.size, flat.in_dim, flat.out_dim, flat.flags, &nin, &nout));
  CHECK(nin == 0x40 && nout == 0x40);
  memset(out, kUntouched, sizeof out);
  pica::texture_copy(flat, in + 0x60, out + 0x10);
  CHECK(memcmp(out + 0x10, in + 0x60, 0x40) == 0 && out[0xF] == kUntouched &&
        out[0x50] == kUntouched);

  // A large copy: 0xBB800 bytes, input lines of 0x3C0 units, output lines of 0x3C0 with a gap of
  // 0x40: 50 lines; 49 whole output strides and a last line, 49 * 0x4000 + 0x3C00.
  CHECK(sizes(0xBB800, 0x3C0, 0x4003C0, 0xC, &nin, &nout) && nin == 0xBB800 &&
        nout == 49 * 0x4000 + 0x3C00);
  // The limits that pass: 192 bytes with gaps, 16 without.
  CHECK(sizes(0xC0, 1u << 16 | 1, 1, 0xC, &nin, &nout) && nin == 0xC0 + 11 * 0x10);
  CHECK(sizes(0x10, 0, 0, 0x8, &nin, &nout) && nin == 0x10 && nout == 0x10);

  // Refused: no bit 3 (the engine's DisplayTransfer), any bit but 2 and 3, gaps without bit 2, a
  // width 0 with gaps, a size not a multiple of 16, below 192 with gaps or 16 without, above
  // 64 MiB.
  const uint32_t refused[][4] = {
      {0x300, 1u << 16 | 5, 2u << 16 | 4, 0x4}, {0x300, 5, 4, 0x0},
      {0x300, 5, 4, 0x9},                       {0x300, 5, 4, 0x1C},
      {0x300, 5, 4, 0x10C},                     {0x300, 5, 4, 0x0100000C},
      {0x300, 1u << 16 | 5, 4, 0x8},            {0x300, 5, 2u << 16 | 4, 0x8},
      {0x300, 1u << 16, 4, 0xC},                {0x300, 5, 2u << 16, 0xC},
      {0x308, 5, 4, 0xC},                       {0x308, 5, 4, 0x8},
      {0xB0, 5, 4, 0xC},                        {0x0, 0, 0, 0x8},
      {0x4000010, 0, 0, 0x8}};
  for (const auto& r : refused) CHECK(!sizes(r[0], r[1], r[2], r[3], &nin, &nout));
  return pass("texcopy");
}
