// A second DisplayTransfer of a buffer that has not changed makes no pass (runtime/pica/replay/
// targets.cpp, transfer, #277): into the same destination nothing is done in GL, into another the
// first output's texture is copied, and both destinations get the bytes of the CPU's transfer.
// After a draw the transfer is a pass again. A 240x320 buffer at 1x to RGB8.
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
constexpr uint32_t kW = 240, kH = 320, kIn = kW * kH * 4, kOut = kW * kH * 3;
const pica::Transfer kTransfer = {kW, kH, kW, kH, 0x00001000};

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

void paint(float red) {
  glEnable(GL_SCISSOR_TEST);
  glScissor(0, 0, 100, 100);
  glClearColor(red, 0.5f, 0.25f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT);
  glDisable(GL_SCISSOR_TEST);
}

void transfer(targets::Targets& t, uint32_t dst) {
  bool done = false;
  CHECK(t.transfer(kTransfer, kColour, kIn, dst, kOut, &done));
  CHECK(done);
}

// How many copies in GL the line names `what`.
int made(const char* what) {
  static char line[512], key[64];
  profile::format_tally(line, sizeof line, profile::kGlCopies);
  snprintf(key, sizeof key, " x %s ", what);
  const char* at = strstr(line, key);
  if (at == nullptr) return 0;
  while (at > line && at[-1] >= '0' && at[-1] <= '9') --at;
  return atoi(at);
}

}  // namespace

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);
  profile::reset();
  profile::on = true;
  for (uint32_t i = 0; i < kIn; ++i) mem(kColour)[i] = uint8_t(i * 11);
  pica::Gpu g;
  targets::Targets t(vram);
  g.set_renderer(&t);
  setup(g);
  CHECK(t.bind(g) == pica::kNumRegs);
  paint(1.0f);
  put(g, 0x111, 1);

  transfer(t, kOne);
  transfer(t, kOne);
  transfer(t, kTwo);
  CHECK(profile::gl_transfer_passes == 1 && made("transfer from another") == 1);
  CHECK(t.sync(kOne, kOut, false));
  CHECK(t.sync(kTwo, kOut, false));
  CHECK(memcmp(mem(kOne), mem(kTwo), kOut) == 0);
  CHECK(t.sync(kColour, kIn, false));
  static uint8_t cpu[kOut], before[kOut];
  pica::display_transfer(kTransfer, mem(kColour), cpu);
  CHECK(memcmp(mem(kOne), cpu, kOut) == 0);
  memcpy(before, cpu, kOut);

  CHECK(t.bind(g) == pica::kNumRegs);
  paint(0.0f);
  put(g, 0x111, 1);
  transfer(t, kOne);
  CHECK(profile::gl_transfer_passes == 2);
  CHECK(t.sync(kOne, kOut, false));
  CHECK(memcmp(mem(kOne), before, kOut) != 0);
  CHECK(t.finish());
  CHECK(glGetError() == GL_NO_ERROR);
  return pass("target_transfer_again");
}
