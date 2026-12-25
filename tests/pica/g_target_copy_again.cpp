// Copy an unchanged colour buffer twice. Only vkgl at 1x copies the live target directly.
// All other paths use a pass. Reusing the destination takes no GL work, and a second
// destination copies the first snapshot. Check both snapshots against the CPU path.
#include <GLES3/gl32.h>
#include <stdlib.h>

#include "egl.h"
#include "pica_test.h"
#include "profile.h"
#include "targets.h"
#include "transfer.h"

namespace {

uint8_t vram[pica::kVramBytes];
constexpr uint32_t kColour = 0x18300000, kDepth = 0x18400000, kOne = 0x18500000,
                   kTwo = 0x18580000;
constexpr uint32_t kBytes = 240 * 320 * 4;
const pica::TextureCopy kCopy = {kBytes, 0x000001E0, 0x000001E0, 0xC};

void put(pica::Gpu& g, uint32_t id, uint32_t value, uint32_t mask = 0xF) {
  const uint32_t w[] = {value, hdr(id, mask, 0, false)};
  g.submit(w, 2);
}

void setup(pica::Gpu& g) {
  const uint32_t dim = 1u << 24 | (320 - 1) << 12 | 240;
  const uint32_t regs[][2] = {{0x117, 0x2},         {0x116, 0x3},           {0x11B, 0},
                              {0x11E, dim},         {0x06E, dim},           {0x11D, kColour >> 3},
                              {0x11C, kDepth >> 3}, {0x112, 0xF}, {0x113, 0xF}, {0x114, 3}, {0x115, 3}};
  for (const auto& r : regs) put(g, r[0], r[1]);
}

uint8_t* mem(uint32_t pa) { return vram + (pa - pica::kVramPhysical); }

void paint(float red) {
  glEnable(GL_SCISSOR_TEST);
  glScissor(0, 0, 100, 100);
  glClearColor(red, 0.5f, 0.25f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT);
  glDisable(GL_SCISSOR_TEST);
}

void copy(targets::Targets& t, uint32_t dst) {
  bool done = false;
  CHECK(t.texture_copy(kCopy, kColour, kBytes, dst, kBytes, &done));
  CHECK(done);
}

int count(const char* label) {
  static char line[512];
  profile::format_tally(line, sizeof line, profile::kGlCopies);
  const char* at = strstr(line, label);
  if (at == nullptr) return 0;
  while (at > line && at[-1] >= '0' && at[-1] <= '9') --at;
  return atoi(at);
}

void exercise(bool scaled) {
  targets::native_screens = scaled;
  profile::reset();
  profile::on = true;
  for (uint32_t i = 0; i < kBytes; ++i) mem(kColour)[i] = uint8_t(i * 11);
  pica::Gpu g;
  targets::Targets t(vram);
  g.set_renderer(&t);
  setup(g);
  CHECK(t.bind(g) == pica::kNumRegs);
  paint(1.0f);
  put(g, 0x111, 1);

#ifdef MSR_VULKAN
  const bool direct = !scaled;
#else
  const bool direct = false;
#endif
  auto snapshots = [&](int expected) {
    CHECK(count(" x TextureCopy pass ") == (direct ? 0 : expected));
    CHECK(count(" x TextureCopy direct ") == (direct ? expected : 0));
  };
  copy(t, kOne);
  snapshots(1);
  copy(t, kOne);
  copy(t, kTwo);
  snapshots(1);
  CHECK(count(" x TextureCopy from another ") == 1);
  CHECK(t.sync(kOne, kBytes, false));
  CHECK(t.sync(kTwo, kBytes, false));
  CHECK(memcmp(mem(kOne), mem(kTwo), kBytes) == 0);
  // The CPU's copy of the buffer's bytes.
  CHECK(t.sync(kColour, kBytes, false));
  static uint8_t cpu[kBytes];
  pica::texture_copy(kCopy, mem(kColour), cpu);
  CHECK(memcmp(mem(kOne), cpu, kBytes) == 0);

  // After a draw a fresh snapshot must hold the new texels.
  CHECK(t.bind(g) == pica::kNumRegs);
  paint(0.0f);
  put(g, 0x111, 1);
  copy(t, kOne);
  snapshots(2);
  CHECK(t.sync(kOne, kBytes, false));
  CHECK(memcmp(mem(kOne), cpu, kBytes) != 0);
  CHECK(t.finish());
  CHECK(glGetError() == GL_NO_ERROR);
}

}  // namespace

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);
  exercise(false);
  exercise(true);
  targets::native_screens = false;
  return pass("target_copy_again");
}
