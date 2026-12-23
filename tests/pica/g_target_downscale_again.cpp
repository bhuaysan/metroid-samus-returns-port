// A 2x2 downscale from the same input makes no pass (runtime/pica/replay/targets.cpp,
// transfer_downscale2, #277): one 240x400 buffer copied into two 256x512 textures, each then
// downscaled. Into the same destination nothing is done in GL, into another the first output's
// texture is copied, also from the second copy of the buffer when the memory no copy covers holds
// the same bytes; where it does not, the pass is made. Every output has the CPU's bytes.
#include <GLES3/gl32.h>

#include "egl.h"
#include "pica_test.h"
#include "profile.h"
#include "targets.h"
#include "transfer.h"

namespace {

uint8_t vram[pica::kVramBytes];
constexpr uint32_t kW = 240, kH = 400, kTexW = 256, kTexH = 512;
constexpr uint32_t kColour = 0x18000000, kDepth = 0x18100000;
constexpr uint32_t kTexA = 0x18200000, kTexB = 0x18300000;
constexpr uint32_t kOut = 0x18400000, kOther = 0x18440000;
constexpr uint32_t kColourBytes = kW * kH * 4, kTexBytes = kTexW * kTexH * 4,
                   kOutBytes = kTexBytes / 4;
const pica::TextureCopy kCopy = {kColourBytes, 0x000001E0, 0x002001E0, 0xC};
const pica::Transfer kTransfer = {kTexW, kTexH, kTexW, kTexH, 0x02000020};

void put(pica::Gpu& g, uint32_t id, uint32_t value, uint32_t mask = 0xF) {
  const uint32_t w[] = {value, hdr(id, mask, 0, false)};
  g.submit(w, 2);
}

void setup(pica::Gpu& g) {
  const uint32_t dim = 1u << 24 | (kH - 1) << 12 | kW;
  const uint32_t regs[][2] = {{0x117, 0x2},         {0x116, 0x3},           {0x11B, 0},
                              {0x11E, dim},         {0x06E, dim},           {0x11D, kColour >> 3},
                              {0x11C, kDepth >> 3}, {0x112, 0xF}, {0x113, 0xF}, {0x114, 3}, {0x115, 3}};
  for (const auto& r : regs) put(g, r[0], r[1]);
}

uint8_t* mem(uint32_t pa) { return vram + (pa - pica::kVramPhysical); }

// The CPU's output from the buffer's bytes and the input texture's own bytes around the copy.
void expected(const uint8_t* colour, uint8_t around, uint8_t odd, uint8_t* out) {
  static uint8_t tex[kTexBytes];
  memset(tex, around, sizeof tex);
  tex[kTexBytes - 1] = odd;
  pica::texture_copy(kCopy, colour, tex);
  pica::display_transfer(kTransfer, tex, out);
}

}  // namespace

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);
  profile::reset();
  profile::on = true;
  for (uint32_t i = 0; i < kColourBytes; ++i) mem(kColour)[i] = uint8_t(i * 11 + i / 960);
  memset(mem(kTexA), 0x33, kTexBytes);
  memset(mem(kTexB), 0x33, kTexBytes);
  pica::Gpu g;
  targets::Targets t(vram);
  g.set_renderer(&t);
  setup(g);
  CHECK(t.bind(g) == pica::kNumRegs);
  glClearColor(0.25f, 0.5f, 0.75f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT);
  put(g, 0x111, 1);
  uint32_t copy_in = 0, copy_out = 0;
  CHECK(pica::texture_copy_sizes(kCopy, &copy_in, &copy_out));
  const auto copy = [&](uint32_t dst) {
    bool done = false;
    CHECK(t.texture_copy(kCopy, kColour, copy_in, dst, copy_out, &done) && done);
  };
  const auto down = [&](uint32_t src, uint32_t dst) {
    bool done = false;
    CHECK(t.transfer(kTransfer, src, kTexBytes, dst, kOutBytes, &done) && done);
  };
  copy(kTexA);
  copy(kTexB);
  down(kTexA, kOut);
  CHECK(profile::gl_transfer_passes == 1);
  down(kTexA, kOut);    // as it is
  down(kTexB, kOut);    // the same input, from the other copy
  down(kTexB, kOther);  // into another destination: copied
  CHECK(profile::gl_transfer_passes == 1);

  static uint8_t cpu[kOutBytes], colour[kColourBytes];
  CHECK(t.sync(kOut, kOutBytes, false));
  CHECK(t.sync(kOther, kOutBytes, false));
  CHECK(t.sync(kColour, kColourBytes, false));
  memcpy(colour, mem(kColour), sizeof colour);
  expected(colour, 0x33, 0x33, cpu);
  CHECK(memcmp(mem(kOut), cpu, sizeof cpu) == 0);
  CHECK(memcmp(mem(kOther), cpu, sizeof cpu) == 0);

  // One byte of memory no copy covers differs: the pass is made. The buffer is as it was.
  CHECK(t.bind(g) == pica::kNumRegs);
  put(g, 0x111, 1);
  copy(kTexA);
  copy(kTexB);
  down(kTexA, kOut);
  const uint64_t passes = profile::gl_transfer_passes;
  CHECK(t.sync(kTexB + kTexBytes - 256, 256, true));
  mem(kTexB)[kTexBytes - 1] = 0x44;
  down(kTexB, kOther);
  CHECK(profile::gl_transfer_passes == passes + 1);
  CHECK(t.sync(kOther, kOutBytes, false));
  CHECK(t.sync(kColour, kColourBytes, false));
  memcpy(colour, mem(kColour), sizeof colour);
  expected(colour, 0x33, 0x44, cpu);
  CHECK(memcmp(mem(kOther), cpu, sizeof cpu) == 0);
  CHECK(t.finish());
  CHECK(glGetError() == GL_NO_ERROR);
  return pass("target_downscale_again");
}
