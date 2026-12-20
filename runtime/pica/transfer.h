// The transfer engine's DisplayTransfer: the copies between the GPU's tiled buffers and the
// linear framebuffers the screens show. Memory to memory, no GL.
// Pages: https://www.3dbrew.org/wiki/GPU/External_Registers ("Transfer Engine", "Tiled to
// linear", "Tiled to tiled"), https://www.3dbrew.org/wiki/GSP_Shared_Memory ("DisplayTransfer",
// "TextureCopy"), gbatek "3DS GPU" (GPU_MEMCOPY_*).
#pragma once

#include <stdint.h>

namespace pica {

// The GX command's words 3-5: the input and output dimensions, each "width (bits 0-15) and
// height (bits 16-31)", and the transfer flags. "Width" is the buffer's first axis: the one
// FRAMEBUFFER_DIM's bits 0-10 give and along which a row of tiles runs; gbatek names the same
// fields the other way round, so below they are the first and second axis.
struct Transfer {
  uint32_t in_w, in_h, out_w, out_h, flags;
};

// What is implemented: tiled RGBA8 in, linear RGB8 out
// (flags bits 8-10 input format 0, 12-14 output format 1), with no other flag but bit 2 (crop:
// the output keeps the first out_w of each in_w pixels along the first axis) or bits 24-25 = 1
// (the 2x1 box-filter downscale: out == in, the first axis halved), not both. Without bit 2
// out_w == in_w; out_h may be below in_h with or without bit 2, keeping the input's first out_h
// lines ("Output dimensions must not be bigger than input ones"; bit 2 "is required when the
// output width is less than the input width for the hardware to properly crop the lines").
// With the 2x1 downscale out == in. Sizes: the first axis a multiple of 16 and >= 64, also when
// halved, the second a multiple of 8 and >= 16 ("Width dimensions must be >= 64", "Height
// dimensions must be >= 16", "aligned to 16 bytes when doing RGB8 transfers", read as pixels),
// neither above 2048.
// Also tiled RGBA4 in, linear RGBA4 out (flags 0x4400: input format 4 in bits 8-10, output
// format 4 in bits 12-14, no other flag): out == in, the first axis a multiple of 8 and >= 64,
// the second a multiple of 8 and >= 16 ("Otherwise they are required to be aligned to 8 bytes",
// read as pixels; "Width dimensions must be >= 64", "Height dimensions must be >= 16"), neither
// above 2048. Also tiled RGBA8 in and out with the 2x2 downscale (flags 0x02000020: bit 5
// tiled->tiled, bits 24-25 = 2, input and output format 0), the output the input halved on both
// axes: out == in in the command's dimensions, the first axis a multiple of 64 and >= 64, the
// second a multiple of 16 and >= 32 ("Tiled to tiled": "Width dimensions must be >= 64", "Height
// dimensions must be >= 32", "Width dimensions are required to be aligned to 64 bytes when
// doing RGB8/RGBA8 transfers", read as pixels as the tiled->linear widths above; the halved
// output's rows must be whole 8x8 tiles), neither above 2048. The output is the (w/2) x (h/2)
// image: gbatek "3DS GPU", GPU_MEMCOPY_DISPLAY_SIZE, "Input size before downscale (the output
// size is the same, unless downscale was used)", and GPU_MEMCOPY_FLAGS bits 24-25, "Output
// Downscale (0=No, 1=Height/2, 2=WidthAndHeight/2, 3=Invalid)". Returns true with the bytes it
// reads and writes, else false.
bool transfer_sizes(const Transfer& t, uint32_t* in_bytes, uint32_t* out_bytes);

// Performs a transfer that transfer_sizes() accepted: `in` and `out` hold its byte counts and do
// not overlap. For RGBA8 to RGB8, output row y (the second axis) is at out + y * 3 * its width,
// from input row y of tiled_index(..., in_w); a pixel is the bytes B, G, R ("Color components are
// laid out in reverse byte order", 3dbrew GPU/External Registers). For RGBA4 to RGBA4, output row
// y is at out + y * 2 * its width and each pixel's two bytes move unchanged from in + 2 *
// tiled_index(x, y, in_w): "non-24-bit pixels are stored as a little-endian values" (same page,
// "Framebuffer color formats"). For RGBA8 to RGBA8 with the 2x2 downscale, input pixel
// (2x + dx, 2y + dy) is at in + 4 * tiled_index(2x + dx, 2y + dy, in_w); output pixel (x, y) is
// at out + 4 * tiled_index(x, y, in_w / 2), its bytes A, B, G, R each the rounded-down mean of
// that byte in the four input pixels (2x, 2y)..(2x + 1, 2y + 1).
void display_transfer(const Transfer& t, const uint8_t* in, uint8_t* out);

// TextureCopy, GX command 4 (3dbrew "GSP Shared Memory", "TextureCopy"): word 3 the size in
// bytes, words 4 and 5 the input and output "Line width | (gap << 16)", word 6 the flags. Widths
// and gaps are "in 16 byte units" (3dbrew "GPU/External Registers", Transfer Engine; gbatek
// "3DS GPU", GPU_MEMCOPY_TEX_*). "No format conversions are done, instead a raw data copy
// is performed from the source to the destination, with a configurable gap between lines": the
// engine reads lines of the input width, skipping the input gap after each, and writes lines of
// the output width, skipping the output gap, "until this amount is copied"; "Gaps do not count
// towards the total size". So byte k of the copy is read at in + (k / iw) (iw + ig) + k % iw and
// written at out + (k / ow) (ow + og) + k % ow, widths and gaps in bytes.
struct TextureCopy {
  uint32_t size, in_dim, out_dim, flags;  // the GX words 3, 4, 5, 6
};

// Accepted: flags bit 3 set and no other bit but bit 2 ("which must be set when gaps are used");
// with bit 2 clear both gaps 0 and a size of at least 16; with it set both widths not 0 and a
// size of at least 192 (smaller ones can hang the GPU, 3dbrew GPU/External Registers); the size a
// multiple of 16 (the register's unit) and at most 64 MiB. Returns true with the bytes the copy
// spans on each side (no gap after its last line), else false.
bool texture_copy_sizes(const TextureCopy& c, uint32_t* in_bytes, uint32_t* out_bytes);

// Performs a copy that texture_copy_sizes() accepted: `in` and `out` hold its spans and do not
// overlap. The output's gaps are not written.
void texture_copy(const TextureCopy& c, const uint8_t* in, uint8_t* out);

}  // namespace pica
