// Texture decoders: the PICA200's texture formats, from the memory layout the texture units
// read to linear RGBA8. Pure functions on memory, no GL, no registers; the texture units choose
// the format, size and address and call texture_decode().
// Pages: gbatek "3DS GPU" ("3DS GPU Texture Formats", "ETC1", "ETC1A4", "3DS Video Texture
// Swizzling"), Khronos "OES_compressed_ETC1_RGB8_texture" (the ETC1 block),
// https://registry.khronos.org/OpenGL/extensions/OES/OES_compressed_ETC1_RGB8_texture.txt.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace pica {

// The format numbers of the texture unit (gbatek "3DS GPU Texture Format numbers").
enum TexFormat : uint32_t {
  kTexRGBA8 = 0, kTexRGB8 = 1, kTexRGBA5551 = 2, kTexRGB565 = 3, kTexRGBA4 = 4, kTexIA8 = 5,
  kTexHILO8 = 6, kTexI8 = 7, kTexA8 = 8, kTexIA4 = 9, kTexI4 = 10, kTexA4 = 11, kTexETC1 = 12,
  kTexETC1A4 = 13
};

enum class TexResult {
  kOk,
  kNotHandled,  // a format number above 13 (no format on the pages)
  kBadSize,     // width or height not a multiple of 8, zero, or above 1024; or too few bytes
  kBadBlock     // an ETC1 block whose differential colour leaves 0..31 (undefined on the page)
};

// Bytes a w x h texture of `format` occupies, or 0 when texture_decode() would not return kOk
// for the format and size (not handled, or a size it refuses).
size_t texture_bytes(uint32_t format, uint32_t w, uint32_t h);

// Decodes `src` (src_len bytes, at least texture_bytes()): 8x8 tiles one after the other along
// the first axis, then the next row of tiles; inside a tile the pixels interleaved as
// tiled_index() has it, for ETC1 and ETC1A4 the four 4x4 blocks in the same order (gbatek).
// Writes w * h RGBA pixels to `dst`, bytes R, G, B, A, row 0 being the first row in memory (which
// way the sampler counts rows is the texture unit's business). Writes nothing unless it returns
// kOk. Formats: RGBA8 and RGB8 as 32 and 24 bit words, little endian, so the bytes in memory are
// A, B, G, R and B, G, R; RGBA4, RGB565 and IA8 likewise as 16 bit words (IA8: alpha in bits
// 0-7, intensity in bits 8-15); I8 is grey with alpha FF; A8 is black with the byte as alpha;
// narrower channels widen by replicating their top bits. A4 packs two pixels into a byte, the
// even memory position in bits 0-3 and the odd one in bits 4-7, and is black with the 4 bits as
// alpha (gbatek's table: colour "00h", alpha "Bit3-0"). IA4 is one pixel to a byte, grey from
// bits 4-7 and alpha from bits 0-3 (gbatek's "LA44": colour "Bit7-4", alpha "Bit3-0"). RGBA5551
// is a 16 bit word, R bits 15-11, G 10-6, B 5-1, A bit 0 (0 or FF); HILO8 as a 16 bit word, R
// bits 15-8, G bits 7-0, B 00, A FF; I4 (gbatek's "L4") two pixels to a byte in A4's order, grey
// from the 4 bits, alpha FF. ASSUMPTION: the I4/A4 nibble order and the RGBA5551/HILO8 layouts
// are as described; flips if a 3DS frame shows another order or layout.
TexResult texture_decode(uint32_t format, uint32_t w, uint32_t h, const uint8_t* src,
                         size_t src_len, uint8_t* dst);

}  // namespace pica
