// A fill over a held colour buffer (runtime/pica/replay/targets.h, Targets::sync with the
// writer's bytes): a write that repeats one 32-bit word over exactly the buffer clears it in GL,
// keeps it and its pair held (no load) and leaves it owing VRAM nothing; a depth buffer only
// when the word's depth is 0 or 0xFFFFFF (exact in GL). A write that is not such a fill drops the
// pair as before. 16x16 buffers, 1024 bytes each; the counts below are
// worked out by hand.
#include <GLES3/gl32.h>

#include "egl.h"
#include "pica_test.h"
#include "profile.h"
#include "targets.h"

namespace {

uint8_t vram[pica::kVramBytes];
constexpr uint32_t kW = 16, kH = 16, kBytes = kW * kH * 4;
constexpr uint32_t kColour = 0x18200000, kDepth = 0x18210000;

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

uint32_t word(uint32_t pa, uint32_t i) {
  uint32_t v;
  memcpy(&v, vram + (pa - pica::kVramPhysical) + 4 * i, 4);
  return v;
}

// A draw into colour only: a clear to the GL word `rgba` (R in its low byte).
void paint(uint32_t rgba) {
  glClearColor((rgba & 0xFF) / 255.0f, (rgba >> 8 & 0xFF) / 255.0f, (rgba >> 16 & 0xFF) / 255.0f,
               (rgba >> 24) / 255.0f);
  glClear(GL_COLOR_BUFFER_BIT);
}

// Every GL pixel of the bound colour buffer is `rgba`.
bool gl_all(uint32_t rgba) {
  static uint32_t got[kW * kH];
  glReadPixels(0, 0, kW, kH, GL_RGBA, GL_UNSIGNED_BYTE, got);
  for (uint32_t i = 0; i < kW * kH; ++i)
    if (got[i] != rgba) return false;
  return true;
}

// What the writer does after sync(): its bytes into memory.
void write(uint32_t pa, const uint8_t* bytes, uint32_t size) {
  memcpy(vram + (pa - pica::kVramPhysical), bytes, size);
}

uint64_t loads() {
  uint64_t n = 0;
  for (int i = 0; i < profile::kLoadCauses; ++i) n += profile::loads[i].count;
  return n;
}

// A planned fill describes VRAM only until another writer touches it. Synchronisation
// still applies even when the record repeats the very same bytes.
void records() {
  pica::Gpu g;
  targets::Targets t(vram);
  g.set_renderer(&t);
  setup(g);
  profile::reset();
  profile::on = true;
  static uint8_t bytes[kBytes];
  memset(bytes, 0x55, sizeof bytes);
  CHECK(t.write_record(kColour, kBytes, bytes, 1));
  CHECK(t.write_record(kColour + 4, kBytes - 8, bytes, 1));
  CHECK(profile::fill_copy_bytes_saved == kBytes - 8);
  CHECK(t.write_record(kDepth, kBytes, bytes, 1));
  CHECK(t.bind(g) == pica::kNumRegs);
  CHECK(profile::fill_scan_bytes_saved == 2 * kBytes);
  CHECK(profile::tally(profile::kClearedLoads) == 1);  // the depth needs an upload
  CHECK(gl_all(0x55555555));
  paint(0x11223344);
  CHECK(!t.write_record(kColour, kBytes, bytes, 1));  // unflushed draw
  put(g, 0x111, 1);
  CHECK(t.write_record(kColour, kBytes, bytes, 1));
  CHECK(profile::fill_copy_bytes_saved == 2 * kBytes - 8);
  CHECK(t.bind(g) == pica::kNumRegs && gl_all(0x55555555));
  paint(0x44332211);
  put(g, 0x111, 1);
  CHECK(t.sync(kColour, 4, false));  // write-back supersedes the fill
  CHECK(word(kColour, 0) == 0x11223344);
  CHECK(t.write_record(kColour, kBytes, bytes, 1));
  CHECK(word(kColour, 0) == 0x55555555);
  CHECK(profile::fill_copy_bytes_saved == 2 * kBytes - 8);

  // The first word still matches after the last byte changed. A scan must find the
  // difference, and the next full fill must actually copy that last byte.
  const uint8_t other = 0x77;
  CHECK(t.write_record(kColour + kBytes - 1, 1, &other, -1));
  profile::reset();
  CHECK(t.bind(g) == pica::kNumRegs);
  CHECK(!gl_all(0x55555555));
  CHECK(profile::tally(profile::kClearedLoads) == 0);
  put(g, 0x110, 1);
  CHECK(t.write_record(kColour, kBytes, bytes, 1));
  CHECK(profile::fill_copy_bytes_saved == 0);
  CHECK(word(kColour, kBytes / 4 - 1) == 0x55555555);
  CHECK(t.sync(kColour + 4, 1, true));
  write(kColour + 4, &other, 1);
  CHECK(t.write_record(kColour, kBytes, bytes, 1));
  CHECK(word(kColour, 1) == 0x55555555 && profile::fill_copy_bytes_saved == 0);
  CHECK(t.finish());

  // A record can start a byte before the held buffer. The buffer starts at the
  // second byte of the repeated word. Its GL clear must agree with VRAM.
  uint8_t shifted[kBytes + 4];
  for (uint32_t i = 0; i < sizeof shifted; ++i) shifted[i] = uint8_t(0x11 * (1 + i % 4));
  CHECK(t.bind(g) == pica::kNumRegs);
  put(g, 0x111, 1);
  CHECK(t.write_record(kColour - 1, sizeof shifted, shifted, 1));
  CHECK(word(kColour, 0) == 0x11443322u);
  CHECK(t.bind(g) == pica::kNumRegs);
  CHECK(gl_all(0x22334411u));
  paint(0x12345678);
  put(g, 0x111, 1);
  CHECK(t.write_record(kColour, kBytes, shifted + 1, 1));
  CHECK(profile::fill_copy_bytes_saved == kBytes);
  CHECK(t.bind(g) == pica::kNumRegs && gl_all(0x22334411u));
  put(g, 0x111, 1);
  // One word covers a range starting before the held surface. The clear
  // must use that word even at a nonzero offset from the record's start.
  const uint8_t compact[4] = {1, 2, 3, 4};
  CHECK(t.write_record(kColour - 8, kBytes + 8, compact, 1));
  CHECK(word(kColour, kW * kH - 1) == 0x04030201);
  CHECK(t.bind(g) == pica::kNumRegs && gl_all(0x01020304));
  put(g, 0x111, 1);
  CHECK(t.finish());
}

}  // namespace

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);

  profile::reset();
  profile::on = true;

  pica::Gpu g;
  targets::Targets t(vram);
  g.set_renderer(&t);
  setup(g);
  CHECK(t.bind(g) == pica::kNumRegs);
  CHECK(loads() == 2);
  paint(0x88776655u);
  put(g, 0x111, 1);
  CHECK(g.status().stop == pica::Stop::kNone);

  // The fill: the VRAM word 0x11223344 (bytes A 0x44, B 0x33, G 0x22, R 0x11) in every pixel.
  static uint8_t fill[kBytes];
  for (uint32_t i = 0; i < kBytes; i += 4) {
    const uint32_t v = 0x11223344u;
    memcpy(fill + i, &v, 4);
  }
  CHECK(t.sync(kColour, kBytes, true, fill));
  write(kColour, fill, kBytes);
  CHECK(profile::gl_fills == 1);
  // The flushed colour was owed; the fill replaced it: no write-back of the old colour.
  CHECK(word(kColour, 0) == 0x11223344u);
  // The pair is still held: binding it loads nothing, and GL holds the fill's colour.
  CHECK(t.bind(g) == pica::kNumRegs);
  CHECK(loads() == 2);
  CHECK(gl_all(0x44332211u));
  // Drawn into and flushed, the end writes the new colour to VRAM.
  paint(0x0A0B0C0Du);
  put(g, 0x111, 1);
  CHECK(t.finish());
  CHECK(word(kColour, 0) == 0x0D0C0B0Au && word(kColour, kW * kH - 1) == 0x0D0C0B0Au);

  // Not a fill: a write with two words drops the pair, so the next bind loads both buffers.
  static uint8_t mixed[kBytes];
  memcpy(mixed, fill, kBytes);
  mixed[kBytes - 1] ^= 1;
  CHECK(t.sync(kColour, kBytes, true, mixed));
  write(kColour, mixed, kBytes);
  CHECK(t.bind(g) == pica::kNumRegs);
  CHECK(loads() == 4 && profile::loads[profile::kLoadWrite].count == 2);
  put(g, 0x111, 1);
  // A uniform write over half the buffer, and one with no bytes given: dropped as before.
  CHECK(t.sync(kColour, kBytes / 2, true, fill));
  CHECK(t.bind(g) == pica::kNumRegs);
  CHECK(loads() == 6);
  put(g, 0x111, 1);
  CHECK(t.sync(kColour, kBytes, true));
  CHECK(t.bind(g) == pica::kNumRegs);
  CHECK(loads() == 8);
  put(g, 0x111, 1);
  // A uniform fill over the depth buffer at a depth between (0x223344): dropped as before.
  CHECK(t.sync(kDepth, kBytes, true, fill));
  CHECK(t.bind(g) == pica::kNumRegs);
  CHECK(loads() == 10);
  CHECK(profile::gl_fills == 1);
  put(g, 0x111, 1);
  // At depth 0xFFFFFF, stencil 0x5A (VRAM word 0x5AFFFFFF), then depth 0, stencil 0x01: each
  // cleared in GL (GL word depth << 8 | stencil), the pair still held, nothing loaded.
  const uint32_t words[2] = {0x5AFFFFFFu, 0x01000000u};
  for (int i = 0; i < 2; ++i) {
    static uint8_t dfill[kBytes];
    for (uint32_t b = 0; b < kBytes; b += 4) memcpy(dfill + b, &words[i], 4);
    CHECK(t.sync(kDepth, kBytes, true, dfill));
    write(kDepth, dfill, kBytes);
    CHECK(profile::gl_fills == uint64_t(2 + i));
    CHECK(t.bind(g) == pica::kNumRegs);
    CHECK(loads() == 10);
    static uint32_t got[kW * kH];
    glReadPixels(0, 0, kW, kH, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, got);
    CHECK(glGetError() == GL_NO_ERROR);
    for (uint32_t p = 0; p < kW * kH; ++p) CHECK(got[p] == ((words[i] & 0xFFFFFF) << 8 | words[i] >> 24));
    put(g, 0x111, 1);
  }
  // The bind marked depth changed, the flush owed: the end writes GL's depth back, the same word.
  CHECK(t.finish());
  CHECK(word(kDepth, 0) == 0x01000000u && word(kDepth, kW * kH - 1) == 0x01000000u);
  CHECK(t.bind(g) == pica::kNumRegs);
  // A fill over a colour buffer drawn into and not flushed cannot go on, as any writer there.
  paint(0x01020304u);
  CHECK(!t.sync(kColour, kBytes, true, fill));
  CHECK(profile::gl_fills == 3);
  put(g, 0x111, 1);
  CHECK(t.finish());

  char line[512];
  profile::format_loads(line, sizeof line);
  CHECK(strstr(line, "; fills in GL 3,") != nullptr);
  records();
  glFinish();
  return pass("target_fill");
}
