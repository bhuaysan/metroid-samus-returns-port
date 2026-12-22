// Synthetic frames of two eyes for the draw-once tests (#262): runtime/pica/replay/once.h's plan
// (t_once.cpp) and the replay with it (g_once.cpp). Two colour and depth buffers of 240 x 320 in
// VRAM, quads drawn into them in turn, copies and transfers of them, as frame records.
#pragma once

#include <stdint.h>
#include <string.h>

#include <vector>

#include "session_test.h"

namespace ot {

using st::kDrawH;
using st::kDrawW;
using st::kVram;

constexpr uint32_t kBytes = kDrawW * kDrawH * 4;
// Physical addresses: the eyes' colour and depth buffers, two textures' places.
constexpr uint32_t kColour[2] = {0x18020000, 0x18070000}, kDepth[2] = {0x18100000, 0x18150000};
constexpr uint32_t kTex[2] = {0x18200000, 0x18250000};
constexpr uint32_t kOut[2] = {0x30100000, 0x30200000};  // the transfers' outputs (virtual)
constexpr uint32_t kIndices = 0x18010100, kVertices = 0x18010200;
inline uint32_t virt(uint32_t phys) { return phys - 0x18000000 + kVram; }

// One frame. A draw moves the quad by (x, y) pixels (c20), into eye `eye`'s buffers; `texture`
// (physical, or 0) is sampled instead of the vertex colour.
struct Eyes {
  st::Frame f;
  st::List l;
  uint32_t lists = 0;
  bool begun = false;
  // Where the next draws' vertices lie (the game writes some quads once for each eye).
  uint32_t vertex_offset = 0;
  // The next draws' buffer height when not kDrawH: the same place bound at another height.
  uint32_t height = 0;
  // When not 0, the record ends with GSP's load at a VBlank pair (FBLOAD), the top screen's
  // framebuffer here.
  uint32_t screen = 0;
  int depth_from = -1;  // the eye whose depth buffer the next draws use, -1 their own

  void vertices(uint8_t shade = 0, uint32_t at = 0) {
    static const uint16_t index[6] = {0, 1, 2, 0, 2, 3};
    float v[4][8];
    const float xs[4] = {-1.0f, -0.5f, -0.5f, -1.0f}, ys[4] = {-1.0f, -1.0f, -0.5f, -0.5f};
    const float u[4] = {0, 1, 1, 0}, w[4] = {0, 0, 1, 1};
    for (uint32_t k = 0; k < 4; ++k) {
      const float one[8] = {xs[k], ys[k], -0.5f, 1, u[k], w[k], float(shade) / 255.0f, 1};
      memcpy(v[k], one, sizeof one);
    }
    f.memory_bytes(virt(kIndices), index, sizeof index);
    // A record's bytes live in the frame: each call is a record of its own.
    f.memory_bytes(virt(kVertices + at), v, sizeof v);
  }
  void fill(uint32_t phys, uint32_t word, uint32_t bytes = kBytes) {
    std::vector<uint32_t> w(bytes / 4, word);
    f.gx({0x02, virt(phys), word, virt(phys) + bytes, 0, 0, 0, 0});
    f.memory_bytes(virt(phys), w.data(), bytes);
  }
  // Both eyes cleared as a frame starts: colour `colour`, depth the far plane.
  void clear(uint32_t colour = 0x202020FF, uint32_t right = 0x202020FF) {
    for (int e = 1; e >= 0; --e) {
      fill(kColour[e], e == 0 ? colour : right);
      fill(kDepth[e], 0x00FFFFFF);
    }
  }
  void setup() {
    if (begun) return;
    begun = true;
    l.w = st::draw_setup();
    const uint32_t code[] = {vt::f1(vt::kAdd, vt::o(0), vt::c(20), vt::v(0), 0),
                             vt::f1(vt::kMov, vt::o(1), vt::v(1), 0, 0),
                             vt::f1(vt::kMov, vt::o(2), vt::v(1), 0, 0), vt::kEnd};
    l.put(0x2CB, 0);
    for (uint32_t w : code) l.put(0x2CC, w);
    l.put(0x04F, 3);
    l.put(0x2BD, 7);
    for (uint32_t k = 0; k < 2; ++k) l.put(0x050 + k, vt::kMap[k]);
    l.put(0x052, 0x1F1F0D0C);  // output 2: texcoord0 u, v
    l.put(0x064, 1);           // TEXUNIT_LOD_ENABLE
    l.put(0x107, 0x1F41);      // depth test Less, depth and colour writes
  }
  void draw(int eye, int x, int y, uint32_t texture = 0) {
    setup();
    l.put(0x11D, kColour[eye] >> 3);
    l.put(0x11C, kDepth[depth_from >= 0 ? depth_from : eye] >> 3);
    // A draw against the other eye's depth buffer only reads it: no test, no write.
    l.put(0x107, depth_from >= 0 ? 0x0F00 : 0x1F41);
    l.put(0x115, depth_from >= 0 ? 0 : 0x2);  // DEPTHBUFFER_WRITE
    l.put(0x080, texture != 0 ? 0x1001 : 0x1000);
    l.put(0x0C0, texture != 0 ? 0x00030003 : 0);
    for (uint32_t s = 1; s < 6; ++s) l.put(s < 4 ? 0x0C0 + 8 * s : 0x0F0 + 8 * (s - 4), 0x000F000F);
    if (texture != 0) {
      l.put(0x082, kDrawW << 16 | kDrawH);
      l.put(0x083, 0);
      l.put(0x084, 0);
      l.put(0x085, texture >> 3);
      l.put(0x08E, 0);
    }
    const uint32_t h = height != 0 ? height : kDrawH;
    const uint32_t dim = 1u << 24 | (h - 1) << 12 | kDrawW;
    l.put(0x11E, dim);
    l.put(0x06E, dim);
    l.put(0x043, st::f24(float(h) / 2));
    // Depth falls with y, so that Less lets a draw over another through or not by its place.
    l.put(0x203, kVertices + vertex_offset - 0x18010000);
    l.uniform(20, float(x) / (kDrawW / 2), float(y) / (kDrawH / 2));
    l.draw();
    l.put(0x111, 1);
    l.put(0x110, 1);
  }
  // Both eyes: draw `n` of the pair, in the game's order (L R, then R L).
  void both(int n, int x, int y, uint32_t left = 0, uint32_t right = 0) {
    draw(n & 1, x, y, (n & 1) == 0 ? left : right);
    draw(~n & 1, x, y, (n & 1) == 0 ? right : left);
  }
  // Ends the command list, if one is being written, and adds it to the frame.
  void end_list() {
    if (!begun) return;
    l.put(0x010, 0x12345678);
    f.list(st::kLinear + 0x1000 + 0x4000 * lists++, l.w);
    l.w.clear();
    begun = false;
  }
  // TextureCopy of a whole buffer as rows of its tiles, the game's form (GL runs it).
  void copy(uint32_t src, uint32_t dst) {
    end_list();
    constexpr uint32_t kLine = kDrawW * 32 / 16;  // a row of 8x8 tiles in units of 16 bytes
    f.gx({0x04, virt(src), virt(dst), kBytes, kLine, kLine, 0xC});
    f.fbinfo(false);
  }
  // DisplayTransfer of a buffer to a linear RGB8 output.
  void transfer(uint32_t src, uint32_t out) {
    end_list();
    f.gx({0x03, virt(src), out, kDrawH << 16 | kDrawW, kDrawH << 16 | kDrawW, 0x1000});
    f.fbinfo(false);
  }
  std::vector<uint8_t> record(uint32_t k) {
    end_list();
    if (screen != 0) {
      const size_t at = f.bytes.size();
      f.fbinfo(true, screen);
      f.bytes[at] = 5;  // the record's type: FBLOAD
    }
    f.fbinfo(false);
    return f.record(k);
  }
};

}  // namespace ot
