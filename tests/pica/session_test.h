// The replay session's test helpers (runtime/pica/replay/replay.h): capture frame records we
// wrote and command lists of register writes, as tests/pica/g_session.cpp and g_leftout.cpp feed
// them to session_frame().
#pragma once

#include <stdint.h>
#include <string.h>

#include <initializer_list>
#include <vector>

#include "pica_test.h"
#include "vsh_test.h"

namespace st {

constexpr uint32_t kGx = 1, kList = 2, kMemory = 3, kFbInfo = 4;
// VRAM at 0x1F000000 (3dbrew "Memory layout"); this title's linear heap at 0x30000000
// (docs/titles/msr.md section 4).
constexpr uint32_t kVram = 0x1F000000, kLinear = 0x30000000;
constexpr uint32_t kBottomIn = kVram + 0x100000, kTopOut = kLinear + 0x100000,
                   kBottomOut = kLinear + 0x300000, kTopOut2 = kLinear + 0x400000;
constexpr uint32_t kTopBytes = 0x2D0 * 400, kBottomBytes = 0x2D0 * 320;

struct Frame {
  std::vector<uint8_t> bytes;
  uint32_t records = 0;
  void word(uint32_t w) {
    for (int i = 0; i < 4; ++i) bytes.push_back(uint8_t(w >> (8 * i)));
  }
  void head(uint32_t type, uint32_t size) {
    word(type);
    word(size);
    ++records;
  }
  // GX command entry: 8 words.
  void gx(std::initializer_list<uint32_t> w) {
    head(kGx, 8 + 32);
    uint32_t n = 0;
    for (uint32_t v : w) word(v), ++n;
    for (; n < 8; ++n) word(0);
  }
  // Framebuffer info for both screens: entry 0 of each, the top screen's right framebuffer the
  // left (AB), RGB8, stride 0x2D0 (the layout make-capture.py's screens_frame writes); all zero
  // when `loaded` is false (GSP's shared memory not yet mapped).
  void fbinfo(bool loaded, uint32_t top_out = kTopOut) {
    head(kFbInfo, 8 + 0x80);
    const uint32_t top[16] = {0x100, 0, top_out, top_out, 0x2D0, 0x121};
    const uint32_t bottom[16] = {0x100, 0, kBottomOut, 0, 0x2D0, 0x101};
    for (uint32_t v : top) word(loaded ? v : 0);
    for (uint32_t v : bottom) word(loaded ? v : 0);
  }
  void memory(uint32_t addr, uint32_t size) {
    head(kMemory, 16 + size);
    word(addr);
    word(size);
    for (uint32_t i = 0; i < size; ++i) bytes.push_back(uint8_t(i * 7 + 3));
  }
  void memory_bytes(uint32_t addr, const void* data, uint32_t size) {
    head(kMemory, 16 + size);
    word(addr);
    word(size);
    const uint8_t* b = static_cast<const uint8_t*>(data);
    bytes.insert(bytes.end(), b, b + size);
  }
  // ProcessCommandList of `list` (command words) at `addr`, and the LIST record it causes.
  void list(uint32_t addr, const std::vector<uint32_t>& list) {
    const uint32_t size = uint32_t(list.size() * 4);
    gx({0x01, addr, size, 0});
    head(kList, 16 + size);
    word(addr);
    word(size);
    for (uint32_t v : list) word(v);
  }
  // The frame record: header, then the records.
  std::vector<uint8_t> record(uint32_t k) const {
    std::vector<uint8_t> r;
    const uint32_t h[4] = {0x4D415246, k, uint32_t(16 + bytes.size()), records};
    r.resize(16);
    memcpy(r.data(), h, 16);
    r.insert(r.end(), bytes.begin(), bytes.end());
    return r;
  }
};

// A command list of register writes (GPU_Internal Registers - 3dbrew.html, Command Header).
struct List {
  std::vector<uint32_t> w;
  void put(uint32_t id, uint32_t value) {
    w.push_back(value);
    w.push_back(hdr(id, 0xF, 0, false));
  }
  void uniform(uint32_t i, float x, float y) {
    const float f[4] = {0, 0, y, x};  // W, Z, Y, X
    put(0x2C0, 0x80000000u | i);
    for (float a : f) {
      uint32_t bits;
      memcpy(&bits, &a, 4);
      put(0x2C1, bits);
    }
  }
  void draw() {
    put(0x25F, 1);
    put(0x22F, 1);
  }
};

// A float as float24 (GPU_Internal Registers - 3dbrew.html): the viewport's half sizes.
uint32_t f24(float f) {
  uint32_t b;
  memcpy(&b, &f, 4);
  if ((b & 0x7FFFFFFF) == 0) return 0;
  return (b >> 31) << 23 | (((b >> 23) & 0xFF) - 127 + 63) << 16 | ((b >> 7) & 0xFFFF);
}

constexpr uint32_t kDrawW = 240, kDrawH = 320, kColourPhys = 0x18020000, kDepthPhys = 0x18100000;

// g_repeats' setup as a command list: the vertex program ADD o0, c20, v0; MOV o1, v1; END, one
// quad (6 indices at VRAM 0x18010100, 4 vertices at 0x18010200) moved by c20, a 240x320 RGBA8
// colour buffer, blend One, Zero, no depth test.
std::vector<uint32_t> draw_setup() {
  List l;
  const uint32_t dim = 1u << 24 | (kDrawH - 1) << 12 | kDrawW;
  const uint32_t regs[][2] = {
      {0x117, 0x2}, {0x116, 0x3}, {0x11B, 0}, {0x11E, dim}, {0x06E, dim},
      {0x11D, kColourPhys >> 3}, {0x11C, kDepthPhys >> 3}, {0x112, 0xF}, {0x113, 0xF},
      {0x114, 0x2}, {0x115, 0x2}, {0x25E, 0x306}, {0x229, 0x100}, {0x253, 0x100},
      {0x227, 0x80000100}, {0x228, 6}, {0x200, 0x18010000 >> 3}, {0x201, 0xFF},
      {0x202, 0x10000000}, {0x242, 1}, {0x2B9, 0xA0000001}, {0x203, 0x200}, {0x204, 0x10},
      {0x205, 0x20200000}, {0x2BB, 0x10}, {0x041, f24(float(kDrawW) / 2)},
      {0x043, f24(float(kDrawH) / 2)}, {0x04C, 0}, {0x06D, 1}, {0x107, 0x0F00}, {0x100, 0x00E40100},
      {0x101, 0x01010000}};
  for (const auto& r : regs) l.put(r[0], r[1]);
  const uint32_t code[] = {vt::f1(vt::kAdd, vt::o(0), vt::c(20), vt::v(0), 0),
                           vt::f1(vt::kMov, vt::o(1), vt::v(1), 0, 0), vt::kEnd};
  l.put(0x2CB, 0);
  for (uint32_t w : code) l.put(0x2CC, w);
  l.put(0x2D5, 0);
  l.put(0x2D6, vt::desc(vt::kAll));
  l.uniform(3, 0, 0);
  l.put(0x2BA, 0x7FFF0000);
  l.put(0x2B0, 0x7FFF0000);
  l.put(0x04F, 2);
  l.put(0x2BD, 3);
  for (uint32_t k = 0; k < 2; ++k) l.put(0x050 + k, vt::kMap[k]);
  return l.w;
}

}  // namespace st
