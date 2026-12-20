// The registers a draw reads, decoded (pica.h, draw_config). No GL, no memory: the
// addresses stay physical, and the renderer fetches what they name.
// Pages: https://www.3dbrew.org/wiki/GPU/Internal_Registers,
// https://www.3dbrew.org/wiki/GPU/Pitfalls, https://www.3dbrew.org/wiki/GPU/Programming_Guide
// and gbatek "3DS GPU".
#include <math.h>
#include <string.h>

#include "pica.h"

namespace pica {

float f24(uint32_t v) {
  const uint32_t sign = (v >> 23 & 1) << 31, e = v >> 16 & 0x7F, m = v & 0xFFFF;
  const uint32_t bits = e == 0 ? sign : sign | (e == 0x7F ? 0xFFu : e + 64) << 23 | m << 7;
  float f;
  memcpy(&f, &bits, 4);
  return f;
}

namespace {

// The vertex arrays and attributes (3dbrew GPU/Internal Registers, "Geometry pipeline registers";
// gbatek "3DS GPU", "Vertex Attribute Arrays"; 3dbrew GPU/Pitfalls, "Vertex attribute alignment"
// and "Vertex stride"):
//   0x200 ATTRIBBUFFERS_LOC bits 1-28 the base, as a physical address >> 3;
//   0x201, 0x202 ATTRIBBUFFERS_FORMAT_LOW/HIGH: per attribute 4 bits, type in bits 0-1 (0 byte,
//         1 unsigned byte, 2 short, 3 float) and components - 1 in 2-3; 0x202 bits 16-27 the
//         fixed-attribute mask, 28-31 the attribute count - 1;
//   0x203 + 3i ATTRIBBUFFERi_OFFSET bits 0-27 "Offset from base vertex arrays address";
//   0x204 + 3i, 0x205 + 3i CONFIG1/2: components 1-12, 4 bits each (0-11 an attribute, 12-15
//         4, 8, 12 or 16 bytes of padding), 0x205 bits 16-23 "Bytes per vertex", 28-31 the
//         number of components (0: the array is not used). "Vertex attributes will be aligned to
//         their component element size", padding "to 4 byte offsets"; the stride "must match
//         the actual size of the vertex";
//   a fixed attribute is used where no array names it: "Any configured arrays will override the
//         fixed value, regardless of the bit setting" (3dbrew GPU/Programming Guide);
//   0x242 VSH_NUM_ATTR and 0x2B9 VSH_INPUTBUFFER_CONFIG bits 0-3: the shader's input attribute
//         count - 1; 0x2BB, 0x2BC VSH_ATTRIBUTES_PERMUTATION_LOW/HIGH: attribute i feeds input
//         register v(bits 4i-4i+3).
// ASSUMPTION: draws use all of it but padding, eight attributes each; flips if a 3DS frame
// shows more.
uint32_t attributes(const Gpu& g, Draw* d) {
  const uint32_t base = g.reg(0x200), high = g.reg(0x202);
  const uint64_t format = g.reg(0x201) | uint64_t(high) << 32;
  const uint64_t perm = g.reg(0x2BB) | uint64_t(g.reg(0x2BC)) << 32;
  const uint32_t n = (high >> 28) + 1, fixed = high >> 16 & 0xFFF;
  if (n > 12) return 0x202;  // 13-16 attributes: there are 12
  if ((base & ~0x1FFFFFFEu) != 0) return 0x200;
  if ((g.reg(0x242) & 0xF) + 1 != n || (g.reg(0x242) & ~0xFu) != 0) return 0x242;
  if ((g.reg(0x2B9) & 0xF) + 1 != n || (g.reg(0x2B9) & 0x00FF00F0) != 0) return 0x2B9;
  d->attributes = n;
  bool in_array[12] = {};
  for (uint32_t b = 0; b < 12; ++b) {
    const uint32_t off = g.reg(0x203 + 3 * b), c2 = g.reg(0x205 + 3 * b), count = c2 >> 28;
    const uint64_t comps = g.reg(0x204 + 3 * b) | uint64_t(c2 & 0xFFFF) << 32;
    d->buffer[b] = {count != 0, (base << 3) + off, c2 >> 16 & 0xFF};
    if (count == 0) continue;
    if ((off & 0xF0000000) != 0 || uint64_t(base) * 8 + off > 0xFFFFFFFFu)
      return 0x203 + 3 * b;
    if (count > 12 || (c2 & 0x0F000000) != 0) return 0x205 + 3 * b;
    uint32_t pos = 0;
    for (uint32_t i = 0; i < count; ++i) {
      const uint32_t c = comps >> (4 * i) & 0xF, config = i < 8 ? 0x204 + 3 * b : 0x205 + 3 * b;
      if (c >= 12) {
        pos = ((pos + 3) & ~3u) + 4 * (c - 11);
        continue;
      }
      if (c >= n || in_array[c]) return config;
      const uint32_t type = format >> (4 * c) & 3, size = (format >> (4 * c + 2) & 3) + 1;
      const uint32_t bytes = type == 3 ? 4 : type == 2 ? 2 : 1;
      pos = (pos + bytes - 1) / bytes * bytes;
      Attribute& a = d->attr[c];
      a = {false, 0, uint8_t(type), uint8_t(size), uint8_t(b), pos, {0, 0, 0, 0}};
      in_array[c] = true;
      pos += bytes * size;
    }
    if (pos != d->buffer[b].stride) return 0x205 + 3 * b;
  }
  uint32_t regs = 0;
  for (uint32_t c = 0; c < n; ++c) {
    Attribute& a = d->attr[c];
    if (!in_array[c]) {
      uint32_t xyzw[4];
      if (!(fixed >> c & 1)) return 0x202;
      if (!g.fixed_attribute(c, xyzw)) return 0x233;
      a = {true, 0, 0, 0, 0, 0, {f24(xyzw[0]), f24(xyzw[1]), f24(xyzw[2]), f24(xyzw[3])}};
    }
    a.reg = uint8_t(perm >> (4 * c) & 0xF);
    if (regs >> a.reg & 1) return c < 8 ? 0x2BB : 0x2BC;
    regs |= 1u << a.reg;
  }
  return kNumRegs;
}

}  // namespace

// What else a DRAWELEMENTS reads (3dbrew GPU/Internal Registers; gbatek "3DS GPU"):
//   0x25E PRIMITIVE_CONFIG bits 8-9 the mode (0 triangles, 1 strip, 2 fan, 3 "geometry
//         primitive"), 0-3 the output count (the shader's); 0x229 GEOSTAGE_CONFIG and 0x253
//         GEOSTAGE_CONFIG2 bit 8 "Drawing triangle elements", 0x253 bit 0 "0 = draw elements".
//         Both bits 8 are 1 "when using vertex buffers and drawing elements in triangles mode",
//         else 0. ASSUMPTION: mode 3 with both set is a triangle list, as mode 0 names one; flips
//         if a 3DS frame shows such a draw as anything else. Mode 1 with both clear is the strip;
//   0x245 START_DRAW_FUNC0 bit 0 "0 = drawing";
//   0x227 INDEXBUFFER_CONFIG bits 0-27 the offset from the base, 31 "1 = unsigned short";
//         0x228 NUMVERTICES the index count;
//   0x040 FACECULLING_CONFIG bits 0-1: 0 none, 1 "Front Face (Counter Clockwise)", 2 "Back
//         Face (Counter Clockwise)"; 3 is not on the page (gbatek: "Same as 0");
//   0x041, 0x043 VIEWPORT_WIDTH, _HEIGHT float24 "width / 2", "height / 2"; 0x068 VIEWPORT_XY
//         bits 0-9 X, 16-25 Y, signed; 0x042, 0x044 (2 / size) are not read;
//   0x04C DEPTHMAP_TRANSFORM_ENABLE bit 0: "depth = GPUREG_DEPTHMAP_SCALE * z / w +
//         GPUREG_DEPTHMAP_OFFSET. When disabled ... depth = -z / w"; 0x04D, 0x04E float24;
//         0x06D DEPTHMAP_MODE bit 0: "Depth buffer mode (0 = W-buffer, 1 = Z-buffer)"; in
//         W-buffer mode the depth map's result is multiplied by the clip-space w;
//   0x107 DEPTH_COLOR_MASK bit 0 depth test, 4-6 its function, 8-11 R, G, B, A writes, 12 the
//         depth write; with the test off "it will instead behave as if the depth function were
//         set to Always", writes included. 0x113 COLORBUFFER_WRITE, 0x114 DEPTHBUFFER_READ and
//         0x115 DEPTHBUFFER_WRITE enable the buffers' reads and writes as well.
// What is not implemented stops: 8-bit indices, modes 0 and 2, culling 3 (not on 3dbrew
// GPU/Internal Registers), DEPTHMAP_MODE other than 0 or 1, a stencil write, a depth test without
// the depth read enabled.
uint32_t draw_config(const Gpu& g, Draw* d) {
  memset(d, 0, sizeof *d);
  const uint32_t prim = g.reg(0x25E), geo = g.reg(0x229), geo2 = g.reg(0x253);
  const uint32_t mode = prim >> 8 & 3;
  if ((prim & ~0x30Fu) != 0 || mode == 0 || mode == 2) return 0x25E;
  const bool triangles = mode == 3;
  if ((geo & ~0x100u) != 0 || (geo >> 8 & 1) != triangles) return 0x229;
  if ((geo2 & ~0x100u) != 0 || (geo2 >> 8 & 1) != triangles) return 0x253;
  if (g.reg(0x245) != 0) return 0x245;
  d->primitive = triangles ? Primitive::kTriangles : Primitive::kTriangleStrip;
  const uint32_t index = g.reg(0x227);
  if ((index & 0xF0000001) != 0x80000000 ||
      uint64_t(g.reg(0x200)) * 8 + (index & 0x0FFFFFFF) > 0xFFFFFFFFu)
    return 0x227;
  d->index_addr = (g.reg(0x200) << 3) + (index & 0x0FFFFFFF);
  d->count = g.reg(0x228);
  if (d->count < 3 || (triangles && d->count % 3 != 0)) return 0x228;
  const uint32_t stop = attributes(g, d);
  if (stop != kNumRegs) return stop;
  const uint32_t cull = g.reg(0x040);
  if (cull > 2) return 0x040;
  d->cull = uint8_t(cull);
  for (uint32_t id = 0x041; id <= 0x043; id += 2) {
    const float size = 2 * f24(g.reg(id));
    if ((g.reg(id) & 0xFF000000) != 0 || !(size >= 1 && size <= 1024) || size != floorf(size))
      return id;
    (id == 0x041 ? d->viewport_w : d->viewport_h) = uint32_t(size);
  }
  const uint32_t xy = g.reg(0x068);
  if ((xy & ~0x03FF03FFu) != 0) return 0x068;
  d->viewport_x = int32_t(xy << 22) >> 22;
  d->viewport_y = int32_t(xy << 6) >> 22;
  if ((g.reg(0x04C) & ~1u) != 0) return 0x04C;
  const bool transform = g.reg(0x04C) == 1;
  d->depth_scale = transform ? f24(g.reg(0x04D)) : -1.0f;
  d->depth_offset = transform ? f24(g.reg(0x04E)) : 0.0f;
  for (uint32_t id = 0x04D; transform && id <= 0x04E; ++id)
    if (g.reg(id) >> 24 != 0) return id;
  const uint32_t depth_mode = g.reg(0x06D);
  if (depth_mode > 1) return 0x06D;
  d->w_buffer = depth_mode == 0;
  const uint32_t mask = g.reg(0x107);
  if ((mask & ~0x1F71u) != 0) return 0x107;
  Framebuffer fb;
  const uint32_t fb_stop = framebuffer(g, &fb);
  if (fb_stop != kNumRegs) return fb_stop;
  if (fb.stencil_write) return 0x115;
  d->depth_test = (mask & 1) != 0;
  if (d->depth_test && !(g.reg(0x114) >> 1 & 1)) return 0x114;
  d->depth_func = uint8_t(mask >> 4 & 7);
  d->depth_write = (mask >> 12 & 1) != 0 && fb.depth_write;
  for (int c = 0; c < 4; ++c) d->colour_write[c] = (mask >> (8 + c) & 1) != 0 && fb.colour_write;
  return kNumRegs;
}

}  // namespace pica
