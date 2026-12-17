// A GL failure in Targets::bind(), invalidate() or sync() (what a draw's sync() calls) is ours,
// not the caller's: Targets::gl_line() gives the whole line "GL: <site> 0x<glGetError value> frame
// <n>: <what>", which the replay prints as a FAIL instead of "pica: STOP FRAMEBUFFER_FLUSH
// (0x111)". The failure is injected without any hook in the code under test: a GL error left
// pending (glEnable of an invalid capability raises GL_INVALID_ENUM, 0x0500) is what the call's
// own glGetError check then meets. Flush makes no GL call, so it cannot fail in GL: the last
// block pins that.
#include <GLES3/gl32.h>

#include "egl.h"
#include "pica_test.h"
#include "targets.h"

namespace {

uint8_t vram[pica::kVramBytes];
constexpr uint32_t kW = 16, kH = 16, kColour = 0x18001000, kDepth = 0x18003000;

void put(pica::Gpu& g, uint32_t id, uint32_t value, uint32_t mask = 0xF) {
  const uint32_t w[] = {value, hdr(id, mask, 0, false)};
  g.submit(w, 2);
}

// A 16x16 RGBA8 colour buffer and a D24S8 depth buffer.
void setup(pica::Gpu& g, uint32_t colour_write, uint32_t depth_bits) {
  const uint32_t dim = 1u << 24 | (kH - 1) << 12 | kW;
  const uint32_t regs[][2] = {{0x117, 0x2},         {0x116, 0x3},          {0x11B, 0},
                              {0x11E, dim},         {0x06E, dim},          {0x11D, kColour >> 3},
                              {0x11C, kDepth >> 3}, {0x112, 0xF},          {0x113, colour_write},
                              {0x114, 3},           {0x115, depth_bits}};
  for (const auto& r : regs) put(g, r[0], r[1]);
}

void drain() {
  while (glGetError() != GL_NO_ERROR) {
  }
}
void inject() {
  drain();
  glEnable(0xFFFF);  // GL_INVALID_ENUM, left pending
}

bool line_is(const targets::Targets& t, uint32_t frame, const char* want) {
  char buf[600];
  buf[0] = 0;
  return t.gl_line(buf, sizeof buf, frame) && strcmp(buf, want) == 0;
}

}  // namespace

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);

  // bind(): the pending error is met by its own check after the buffers are loaded and bound.
  {
    pica::Gpu g;
    targets::Targets t(vram);
    g.set_renderer(&t);
    setup(g, 0xF, 0);
    char buf[600] = "untouched";
    CHECK(!t.gl_line(buf, sizeof buf, 1) && strcmp(buf, "untouched") == 0);
    inject();
    CHECK(t.bind(g) == 0x111);
    CHECK(t.gl_failure() != nullptr);
    CHECK(line_is(t, 3, "GL: bind 0x0500 frame 3: loading or binding the buffers failed in GL"));
    // A clean call clears it.
    drain();
    CHECK(t.bind(g) == pica::kNumRegs);
    CHECK(t.gl_failure() == nullptr);
    CHECK(!t.gl_line(buf, sizeof buf, 1) && strcmp(buf, "untouched") == 0);
  }

  // invalidate(): after a flush of the colour buffer, a draw that wrote only depth leaves the
  // flushed colour owed to VRAM; the invalidate writes it back (glReadPixels) first.
  {
    pica::Gpu g;
    targets::Targets t(vram);
    g.set_renderer(&t);
    setup(g, 0xF, 0);
    CHECK(t.bind(g) == pica::kNumRegs);
    uint32_t stop = 0;
    CHECK(t.flush(g, &stop));
    put(g, 0x113, 0);
    put(g, 0x115, 2);
    CHECK(t.bind(g) == pica::kNumRegs);
    inject();
    CHECK(!t.invalidate(g, &stop));
    CHECK(stop == 0x110);
    CHECK(t.gl_failure() != nullptr && t.stop_case() == nullptr);
    CHECK(line_is(t, 7, "GL: invalidate 0x0500 frame 7: glReadPixels of the colour buffer failed"));
  }

  // sync(), as a draw's reads of its index, vertex and texture memory call it: a read of the
  // flushed colour buffer's bytes writes them back first.
  {
    pica::Gpu g;
    targets::Targets t(vram);
    g.set_renderer(&t);
    setup(g, 0xF, 0);
    CHECK(t.bind(g) == pica::kNumRegs);
    uint32_t stop = 0;
    CHECK(t.flush(g, &stop));
    inject();
    CHECK(!t.sync(kColour, 16, false));
    CHECK(t.gl_failure() != nullptr);
    CHECK(line_is(t, 2, "GL: sync 0x0500 frame 2: glReadPixels of the colour buffer failed"));
    // The same read with no error pending works, and leaves no line.
    drain();
    CHECK(t.sync(kColour, 16, false));
    char buf[600];
    CHECK(!t.gl_line(buf, sizeof buf, 2));
  }

  // bind() calls sync() inside: the line names bind(), the call the draw made.
  {
    pica::Gpu g;
    targets::Targets t(vram);
    g.set_renderer(&t);
    setup(g, 0xF, 0);
    CHECK(t.bind(g) == pica::kNumRegs);
    uint32_t stop = 0;
    CHECK(t.flush(g, &stop));
    // A second pair elsewhere that shares a byte with the held one: bind() writes the held one
    // back, which fails in glReadPixels, inside bind().
    put(g, 0x11D, (kColour + 0x100) >> 3);
    put(g, 0x11C, (kDepth + 0x100) >> 3);
    inject();
    CHECK(t.bind(g) == 0x111);
    CHECK(line_is(t, 5, "GL: bind 0x0500 frame 5: glReadPixels of the colour buffer failed"));
  }

  // What is not a GL failure is not a line: a register stop of bind(), the case sync() stops at
  // (a write over a buffer changed and not flushed), and flush(), which makes no GL call.
  {
    pica::Gpu g;
    targets::Targets t(vram);
    g.set_renderer(&t);
    setup(g, 0xF, 0);
    CHECK(t.bind(g) == pica::kNumRegs);
    char buf[600];
    CHECK(!t.sync(kColour, 16, true));  // changed, not flushed
    CHECK(t.gl_failure() == nullptr && !t.gl_line(buf, sizeof buf, 1));
    put(g, 0x11D, (kColour + 0x1000) >> 3);
    CHECK(t.bind(g) == 0x11D);  // moved while changed
    CHECK(!t.gl_line(buf, sizeof buf, 1));
    put(g, 0x11D, kColour >> 3);
    inject();
    uint32_t stop = 0;
    CHECK(t.flush(g, &stop));
    CHECK(t.gl_failure() == nullptr && !t.gl_line(buf, sizeof buf, 1));
    drain();
  }

  return pass("glfail");
}
