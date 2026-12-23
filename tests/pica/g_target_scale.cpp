// A buffer used again at another height and another scale (runtime/pica/replay/targets.cpp,
// Targets::bind and resample()): with native_screens a pair 400 rows high and one 320 rows high in
// the same place are held at different scales (the RG DS: 8/5 and 2; the RG DS Plus: 16/5 x 64/25
// and 16/5), so the rows both have cannot be copied. They are resampled in GL, and every GL pixel
// of colour, depth and stencil must be the one the way through memory gives: the first pair
// written to VRAM and the second loaded from it by a Targets of its own. Both directions, both
// widths, a stencil of one value and one that differs from place to place, parts cleared through a
// scissor at single GL pixels, and the source set aside or held and already written to memory.
#include <GLES3/gl32.h>

#include <vector>

#include "egl.h"
#include "pica_test.h"
#include "profile.h"
#include "targets.h"

namespace {

uint8_t vram[pica::kVramBytes];
constexpr uint32_t kColour = pica::kVramPhysical + 0x100000;
constexpr uint32_t kDepth = pica::kVramPhysical + 0x200000;
constexpr uint32_t kOtherColour = pica::kVramPhysical + 0x300000;
constexpr uint32_t kOtherDepth = pica::kVramPhysical + 0x400000;
constexpr uint32_t kBytes = 400 * 480 * 4;

void put(pica::Gpu& g, uint32_t id, uint32_t value, uint32_t mask = 0xF) {
  const uint32_t w[] = {value, hdr(id, mask, 0, false)};
  g.submit(w, 2);
}

// A w x h pair; the stencil test on (0x105), so that the targets know the clears below may change
// stencil values, when `stencil`.
void setup(pica::Gpu& g, uint32_t colour, uint32_t depth, uint32_t w, uint32_t h, bool stencil) {
  const uint32_t dim = 1u << 24 | (h - 1) << 12 | w;
  const uint32_t regs[][2] = {{0x117, 0x2},          {0x116, 0x3},          {0x11B, 0},
                              {0x11E, dim},          {0x06E, dim},          {0x11D, colour >> 3},
                              {0x11C, depth >> 3},   {0x112, 0xF},          {0x113, 0xF},
                              {0x114, 0x3},          {0x115, 0x3},          {0x105, stencil ? 1u : 0u}};
  for (const auto& r : regs) put(g, r[0], r[1]);
}

// A word of its own at every memory pixel; the stencil one value when `uniform`.
void initial(uint32_t w, bool uniform) {
  memset(vram, 0, sizeof vram);
  for (uint32_t r = 0; r < 400; ++r)
    for (uint32_t x = 0; x < w; ++x) {
      const size_t at = 4 * size_t(pica::tiled_index(x, r, w));
      const uint32_t c = 0xC0000000u | (r << 16) | (x << 7) | ((r * 7 + x * 11) & 0x7F);
      const uint32_t s = uniform ? 0x42u : (r * 5 + x) & 0xFF;
      const uint32_t d = s << 24 | ((r * 40009u + x * 977u) & 0xFFFFFF);
      memcpy(vram + (kColour - pica::kVramPhysical) + at, &c, 4);
      memcpy(vram + (kDepth - pica::kVramPhysical) + at, &d, 4);
    }
}

// Rectangles of the bound pair cleared through a scissor, down to single GL rows and columns.
void paint(uint32_t gw, uint32_t gh, bool uniform) {
  glEnable(GL_SCISSOR_TEST);
  for (uint32_t i = 0; i < 160; ++i) {
    const uint32_t x = (i * 137) % gw, y = (i * 211) % gh;
    const uint32_t width = i % 5 == 0 ? gw : 1 + i % 23, height = i % 7 == 0 ? gh : 1 + i % 19;
    glScissor(GLint(x), GLint(y), GLsizei(i % 7 == 0 ? 1 : width), GLsizei(i % 5 == 0 ? 1 : height));
    glClearColor(float(i) / 255.0f, float(255 - i) / 255.0f, float(i * 3 % 256) / 255.0f, 1.0f);
    glClearDepthf(float(i) / 161.0f);
    glClearStencil(GLint(i * 7 & 0xFF));
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | (uniform ? 0 : GL_STENCIL_BUFFER_BIT));
  }
  glDisable(GL_SCISSOR_TEST);
}

struct Texels {
  std::vector<uint32_t> colour, depth;
};
Texels texels(const targets::Targets& t) {
  const uint32_t gw = t.bound_gl_width(), gh = t.bound_gl_height();
  Texels out;
  out.colour.resize(size_t(gw) * gh);
  out.depth.resize(size_t(gw) * gh);
  glPixelStorei(GL_PACK_ALIGNMENT, 4);
  glReadPixels(0, 0, GLsizei(gw), GLsizei(gh), GL_RGBA, GL_UNSIGNED_BYTE, out.colour.data());
  glReadPixels(0, 0, GLsizei(gw), GLsizei(gh), GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8,
               out.depth.data());
  CHECK(glGetError() == GL_NO_ERROR);
  return out;
}

bool named(profile::Tally tally, const char* what) {
  char line[4000];
  profile::format_tally(line, sizeof line, tally);
  return strstr(line, what) != nullptr;
}

// `held`: the source stays held and is written to memory by a read; else set aside, its
// originals dropped. `gpu`: whether the rows are expected to be resampled in GL.
void run(uint32_t w, uint32_t h1, uint32_t h2, bool uniform, bool held, bool gpu) {
  static uint8_t want_colour[kBytes], want_depth[kBytes];
  const uint32_t bytes = w * 400 * 4;

  // The way through memory.
  initial(w, uniform);
  {
    pica::Gpu g;
    targets::Targets t(vram);
    g.set_renderer(&t);
    setup(g, kColour, kDepth, w, h1, !uniform);
    CHECK(t.bind(g) == pica::kNumRegs);
    paint(t.bound_gl_width(), t.bound_gl_height(), uniform);
    put(g, 0x111, 1);
    CHECK(g.status().stop == pica::Stop::kNone);
    CHECK(t.finish());
  }
  memcpy(want_colour, vram + (kColour - pica::kVramPhysical), bytes);
  memcpy(want_depth, vram + (kDepth - pica::kVramPhysical), bytes);
  Texels want;
  {
    pica::Gpu g;
    targets::Targets t(vram);
    g.set_renderer(&t);
    setup(g, kColour, kDepth, w, h2, false);
    CHECK(t.bind(g) == pica::kNumRegs);
    want = texels(t);
  }

  initial(w, uniform);
  profile::reset();
  profile::on = true;
  pica::Gpu g;
  targets::Targets t(vram);
  g.set_renderer(&t);
  setup(g, kColour, kDepth, w, h1, !uniform);
  CHECK(t.bind(g) == pica::kNumRegs);
  paint(t.bound_gl_width(), t.bound_gl_height(), uniform);
  put(g, 0x111, 1);
  CHECK(g.status().stop == pica::Stop::kNone);
  if (held) {
    CHECK(t.sync(kColour, bytes / 400 * h1, false));
    CHECK(t.sync(kDepth, bytes / 400 * h1, false));
  } else {
    setup(g, kOtherColour, kDepth, w, h1, false);
    CHECK(t.bind(g) == pica::kNumRegs);
    put(g, 0x110, 1);
    setup(g, kColour, kOtherDepth, w, h1, false);
    CHECK(t.bind(g) == pica::kNumRegs);
    put(g, 0x110, 1);
    CHECK(profile::gl_asides == 2);
  }
  CHECK(g.status().stop == pica::Stop::kNone);
  const uint64_t passes = profile::count[profile::kDepthPass];
  const uint64_t uploads = profile::tally(profile::kUploadedLoads);
  setup(g, kColour, kDepth, w, h2, false);
  CHECK(t.bind(g) == pica::kNumRegs);
  const Texels got = texels(t);
  CHECK(got.colour == want.colour);
  CHECK(got.depth == want.depth);
  if (gpu) {
    CHECK(profile::count[profile::kDepthPass] == passes);
    CHECK(named(profile::kGlCopies, "depth rows of another height and scale"));
    CHECK(named(profile::kGlCopies, "colour rows of another height and scale"));
    CHECK(named(profile::kGlCopies, "stencil bit by bit") == !uniform);
    // Only the rows the first buffer does not have come from memory.
    if (h2 < h1) CHECK(profile::tally(profile::kUploadedLoads) == uploads);
  }
  CHECK(t.finish());
  CHECK(memcmp(vram + (kColour - pica::kVramPhysical), want_colour, bytes) == 0);
  CHECK(memcmp(vram + (kDepth - pica::kVramPhysical), want_depth, bytes) == 0);
  profile::on = false;
}

}  // namespace

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);

  // The resample's depth conversion over every one of the 2^24 values, against what the same
  // source reads back as.
  {
    targets::Targets t(vram);
    for (uint32_t part = 0; part < 16; ++part) {
      const bool exact = t.resample_check(part << 20, 1u << 20, 1);
      if (!exact) printf("%s\n", t.gl_failure() != nullptr ? t.gl_failure() : "no conversion");
      CHECK(exact);
    }
  }

  targets::native_screens = true;
  for (uint32_t w : {240u, 480u})
    for (int way = 0; way < 2; ++way)
      for (int uniform = 0; uniform < 2; ++uniform)
        for (int held = 0; held < 2; ++held) {
          const uint32_t h1 = way == 0 ? 400 : 320, h2 = way == 0 ? 320 : 400;
          run(w, h1, h2, uniform != 0, held != 0, true);
        }

  // The RG DS Plus: 400 rows at 64/25, 320 at 16/5. The 80 rows a 400-row buffer takes from
  // memory alone do not end on a GL row, so that direction goes through memory, by name.
  const uint32_t plus[2][2] = {{768, 1024}, {768, 1024}};
  memcpy(targets::screen_size, plus, sizeof plus);
  run(240, 400, 320, true, false, true);
  run(240, 400, 320, false, true, true);
  run(240, 320, 400, true, false, false);
  CHECK(named(profile::kUploadedLoads, "another scale: its shared rows do not end on a GL row"));

  targets::native_screens = false;
  glFinish();
  return pass("target_scale");
}
