// A draw up to its vertex shader (runtime/pica/replay/pipeline.h) on register values
// and memory we wrote, in a headless GLES 3.2 context: the indices and the vertices they name in
// GL buffers (rebased to the smallest index), each attribute at its input register with its
// type, size, stride and offset or its fixed value, the colour and depth buffers bound, the
// viewport, culling, depth test and write masks set, and then the vertex shader's configuration,
// which these draws do not set: they stop at VSH_ENTRYPOINT (g_glsl draws on to the
// fragment stage). Also the memory a draw cannot place, a register Targets::bind names, and a
// vertex array read from a render target that a flush left unwritten.
#include <GLES3/gl32.h>

#include "egl.h"
#include "pica_test.h"
#include "pipeline.h"

namespace {

uint8_t vram[pica::kVramBytes];
uint8_t fcram[pipeline::Pipeline::kFcramBytes];
constexpr uint32_t kBase = 0x18010000, kColour = 0x18020000, kFcram = 0x20000000;

void put(pica::Gpu& g, uint32_t id, uint32_t value, uint32_t mask = 0xF) {
  const uint32_t w[] = {value, hdr(id, mask, 0, false)};
  g.submit(w, 2);
}

// As tests/pica/t_draw.cpp: attribute 0 float x3 in buffer 0 (VRAM, stride 12), 1 unsigned byte
// x4 and 2 short x2 in buffer 2 (FCRAM, offsets 0 and 4, stride 8), 3 fixed (1, -2, 0.5, 0);
// they feed v0, v3, v1, v2. Six 16-bit indices in VRAM; culling back faces; a 16x16 viewport at
// (-2, 3); DEPTH_COLOR_MASK 0x1F41.
const uint32_t kSetup[][2] = {
    {0x117, 0x2}, {0x116, 0x3}, {0x11B, 0}, {0x11E, 1u << 24 | 15 << 12 | 16},
    {0x06E, 1u << 24 | 15 << 12 | 16}, {0x11D, kColour >> 3}, {0x11C, 0x18030000 >> 3},
    {0x112, 0xF}, {0x113, 0xF}, {0x114, 0x2}, {0x115, 0x2},
    {0x25E, 0x306}, {0x229, 0x100}, {0x253, 0x100}, {0x227, 0x80000100}, {0x228, 6},
    {0x200, kBase >> 3}, {0x201, 0x06DB}, {0x202, 0x30080000}, {0x242, 3}, {0x2B9, 0xA0000003},
    {0x203, 0x10}, {0x204, 0x0}, {0x205, 0x100C0000},
    {0x209, kFcram + 0x100 - kBase}, {0x20A, 0x21}, {0x20B, 0x20080000}, {0x2BB, 0x2130},
    {0x040, 2}, {0x041, 0x420000}, {0x043, 0x420000}, {0x068, 3 << 16 | 0x3FE},
    {0x04C, 1}, {0x04D, 0xBF0000}, {0x04E, 0x3E0000}, {0x06D, 1}, {0x107, 0x1F41},
    {0x232, 3}, {0x233, 0x3E}, {0x234, 0xC000}, {0x235, 0x3F0000}};
const uint16_t kIndices[6] = {3, 5, 4, 5, 6, 3};

void setup(pica::Gpu& g) {
  for (const auto& r : kSetup) put(g, r[0], r[1]);
}

void draw(pica::Gpu& g) {
  put(g, 0x25F, 1);
  put(g, 0x22F, 1);
}

// The `n` bytes of GL buffer `buffer` (bound to `target`) equal `want`.
// The arrays are in the pipeline's streams, at an offset (pipeline.h).
bool holds(GLenum target, uint32_t buffer, uint32_t offset, const void* want, size_t n) {
  glBindBuffer(target, buffer);
  GLint size = 0;
  glGetBufferParameteriv(target, GL_BUFFER_SIZE, &size);
  const void* p = glMapBufferRange(target, offset, GLsizeiptr(n), GL_MAP_READ_BIT);
  const bool same = p != nullptr && size_t(size) == pipeline::Pipeline::kStreamBytes &&
                    offset % 4 == 0 && memcmp(p, want, n) == 0;
  glUnmapBuffer(target);
  return same;
}

// Input register `reg` is an array of `size` x `type` with `stride` at `offset` of `buffer`.
bool array_at(GLuint reg, GLint size, GLenum type, GLint stride, uintptr_t offset, uint32_t buffer) {
  GLint on, sz, ty, st, norm, buf;
  void* ptr;
  glGetVertexAttribiv(reg, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &on);
  glGetVertexAttribiv(reg, GL_VERTEX_ATTRIB_ARRAY_SIZE, &sz);
  glGetVertexAttribiv(reg, GL_VERTEX_ATTRIB_ARRAY_TYPE, &ty);
  glGetVertexAttribiv(reg, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &st);
  glGetVertexAttribiv(reg, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED, &norm);
  glGetVertexAttribiv(reg, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &buf);
  glGetVertexAttribPointerv(reg, GL_VERTEX_ATTRIB_ARRAY_POINTER, &ptr);
  return on == GL_TRUE && sz == size && GLenum(ty) == type && st == stride && norm == GL_FALSE &&
         uint32_t(buf) == buffer && uintptr_t(ptr) == offset;
}

GLint get(GLenum what) {
  GLint v[4] = {};
  glGetIntegerv(what, v);
  return v[0];
}

}  // namespace

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);

  // The memory: indices, buffer 0's vertex i = (i, i + 0.5, -i), buffer 2's = unsigned bytes
  // (i, 2i, 3i, 4i) and shorts (-i, 100i); the colour buffer all R 0x11, G 0x22, B 0x33, A 0x44.
  memcpy(vram + (kBase + 0x100 - pica::kVramPhysical), kIndices, sizeof kIndices);
  for (int i = 0; i < 8; ++i) {
    const float f[3] = {float(i), i + 0.5f, -float(i)};
    memcpy(vram + (kBase + 0x10 - pica::kVramPhysical) + 12 * i, f, 12);
    const uint8_t b[4] = {uint8_t(i), uint8_t(2 * i), uint8_t(3 * i), uint8_t(4 * i)};
    const int16_t s[2] = {int16_t(-i), int16_t(100 * i)};
    memcpy(fcram + 0x100 + 8 * i, b, 4);
    memcpy(fcram + 0x104 + 8 * i, s, 4);
  }
  for (uint32_t p = 0; p < 16 * 16; ++p) {
    const uint8_t abgr[4] = {0x44, 0x33, 0x22, 0x11};
    memcpy(vram + (kColour - pica::kVramPhysical) + 4 * p, abgr, 4);
  }

  targets::Targets t(vram);
  pipeline::Pipeline p(t, vram, fcram);
  pica::Gpu g;
  g.set_renderer(&p);
  setup(g);
  draw(g);
  CHECK(line_is(g.status(), "pica: STOP VSH_ENTRYPOINT (0x2BA) frame 0"));

  // The buffers: indices rebased to 3, vertices 3-6 of each array.
  const uint16_t rebased[6] = {0, 2, 1, 2, 3, 0};
  CHECK(get(GL_VERTEX_ARRAY_BINDING) == GLint(p.vao()));
  CHECK(get(GL_ELEMENT_ARRAY_BUFFER_BINDING) == GLint(p.index_buffer()));
  CHECK(holds(GL_ELEMENT_ARRAY_BUFFER, p.index_buffer(), p.index_offset(), rebased, sizeof rebased));
  CHECK(holds(GL_ARRAY_BUFFER, p.vertex_buffer(0), p.vertex_offset(0),
              vram + (kBase + 0x10 + 36 - pica::kVramPhysical), 48));
  CHECK(holds(GL_ARRAY_BUFFER, p.vertex_buffer(2), p.vertex_offset(2), fcram + 0x100 + 24, 32));
  // One after the other in the stream: array 0's 48 bytes, then array 2's.
  CHECK(p.vertex_offset(2) == p.vertex_offset(0) + 48);

  // The attributes at their input registers, as integers not normalized; v2 the fixed value.
  CHECK(array_at(0, 3, GL_FLOAT, 12, p.vertex_offset(0), p.vertex_buffer(0)));
  CHECK(array_at(3, 4, GL_UNSIGNED_BYTE, 8, p.vertex_offset(2), p.vertex_buffer(2)));
  CHECK(array_at(1, 2, GL_SHORT, 8, p.vertex_offset(2) + 4, p.vertex_buffer(2)));
  GLint on = 1;
  float v[4];
  glGetVertexAttribiv(2, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &on);
  glGetVertexAttribfv(2, GL_CURRENT_VERTEX_ATTRIB, v);
  CHECK(on == GL_FALSE && v[0] == 1.0f && v[1] == -2.0f && v[2] == 0.5f && v[3] == 0.0f);
  for (GLuint reg = 4; reg < 16; ++reg) {
    glGetVertexAttribiv(reg, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &on);
    CHECK(on == GL_FALSE);
  }

  // The targets bound (loaded from VRAM) and the draw's state.
  CHECK(get(GL_FRAMEBUFFER_BINDING) != 0);
  uint32_t pixel = 0;
  glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, &pixel);
  CHECK(pixel == 0x44332211u);
  GLint vp[4];
  glGetIntegerv(GL_VIEWPORT, vp);
  CHECK(vp[0] == -2 && vp[1] == 3 && vp[2] == 16 && vp[3] == 16);
  CHECK(glIsEnabled(GL_CULL_FACE) && get(GL_CULL_FACE_MODE) == GL_BACK && get(GL_FRONT_FACE) == GL_CCW);
  CHECK(glIsEnabled(GL_DEPTH_TEST) && get(GL_DEPTH_FUNC) == GL_LESS);
  GLboolean dm = GL_FALSE, cm[4] = {};
  glGetBooleanv(GL_DEPTH_WRITEMASK, &dm);
  glGetBooleanv(GL_COLOR_WRITEMASK, cm);
  CHECK(dm == GL_TRUE && cm[0] && cm[1] && cm[2] && cm[3]);
  CHECK(glGetError() == GL_NO_ERROR);

  // The state is sent only when it differs from what the pipeline sent last or is not
  // known. Changed behind its back, the same draw again leaves it so; after forget_gl_state(),
  // or after a pass of the targets (here the depth buffer's read-back), the draw sends it all.
  {
    auto spoil = [] {
      glViewport(0, 0, 1, 1);
      glDisable(GL_CULL_FACE);
      glDepthFunc(GL_NEVER);
      glDepthMask(GL_FALSE);
      glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    };
    auto again = [&p] {
      pica::Gpu h;
      h.set_renderer(&p);
      setup(h);
      draw(h);
      return line_is(h.status(), "pica: STOP VSH_ENTRYPOINT (0x2BA) frame 0");
    };
    auto drawn = [&] {
      glGetIntegerv(GL_VIEWPORT, vp);
      glGetBooleanv(GL_DEPTH_WRITEMASK, &dm);
      glGetBooleanv(GL_COLOR_WRITEMASK, cm);
      return vp[0] == -2 && vp[1] == 3 && vp[2] == 16 && vp[3] == 16 && glIsEnabled(GL_CULL_FACE) &&
             get(GL_DEPTH_FUNC) == GL_LESS && dm == GL_TRUE && cm[0] && cm[3];
    };
    spoil();
    CHECK(again());
    glGetIntegerv(GL_VIEWPORT, vp);
    CHECK(vp[2] == 1 && !glIsEnabled(GL_CULL_FACE) && get(GL_DEPTH_FUNC) == GL_NEVER);
    p.forget_gl_state();
    CHECK(again() && drawn());
    spoil();
    const uint32_t restores = t.state_restores();
    {
      pica::Gpu h;
      setup(h);
      uint32_t stop = 0;
      CHECK(t.flush(h, &stop));  // owes the buffers to VRAM; the sync reads them back
    }
    CHECK(t.sync(0x18030000, 16 * 16 * 4, false) && t.state_restores() > restores);
    CHECK(again() && drawn());
    // A known item that differs is sent: the viewport moved to (1, 7), the rest as it was.
    {
      pica::Gpu h;
      h.set_renderer(&p);
      setup(h);
      put(h, 0x068, 7 << 16 | 1);
      draw(h);
      glGetIntegerv(GL_VIEWPORT, vp);
      CHECK(vp[0] == 1 && vp[1] == 7 && vp[2] == 16 && glIsEnabled(GL_CULL_FACE));
    }
    CHECK(glGetError() == GL_NO_ERROR);
  }

  // No culling; the depth test off with function Less: GL's test still on, but Always; no depth
  // write; B and A only.
  {
    pica::Gpu h;
    h.set_renderer(&p);
    setup(h);
    put(h, 0x040, 0);
    put(h, 0x107, 0x0C40);
    draw(h);
    CHECK(line_is(h.status(), "pica: STOP VSH_ENTRYPOINT (0x2BA) frame 0"));
    CHECK(!glIsEnabled(GL_CULL_FACE) && glIsEnabled(GL_DEPTH_TEST) && get(GL_DEPTH_FUNC) == GL_ALWAYS);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &dm);
    glGetBooleanv(GL_COLOR_WRITEMASK, cm);
    CHECK(dm == GL_FALSE && !cm[0] && !cm[1] && cm[2] && cm[3]);
  }

  // FACECULLING_CONFIG 1 "Front Face (Counter Clockwise)" and 2 "Back Face (Counter Clockwise)"
  // (https://www.3dbrew.org/wiki/GPU/Internal_Registers) are mirror images: the same
  // counter-clockwise front face, the other face culled. The culling the pipeline last sent is a value, not an
  // on/off: going 0 -> 1 -> 2 -> 1, every change between the two culling values is sent.
  {
    const uint32_t seq[] = {1, 2, 1};
    for (uint32_t v : seq) {
      pica::Gpu h;
      h.set_renderer(&p);
      setup(h);
      put(h, 0x040, v);
      draw(h);
      CHECK(line_is(h.status(), "pica: STOP VSH_ENTRYPOINT (0x2BA) frame 0"));
      CHECK(glIsEnabled(GL_CULL_FACE) && get(GL_FRONT_FACE) == GL_CCW &&
            get(GL_CULL_FACE_MODE) == GLint(v == 1 ? GL_FRONT : GL_BACK));
    }
  }

  // Only the enables that change are sent (pipeline.cpp), so an array the draw before
  // fed and this one does not is off. Attribute 0 now feeds v4 (VSH_ATTRIBUTES_PERMUTATION_LOW
  // 0x2134): v0's array goes off, v4's comes on, v3 and v1 stay.
  {
    pica::Gpu h;
    h.set_renderer(&p);
    setup(h);
    put(h, 0x2BB, 0x2134);
    draw(h);
    CHECK(line_is(h.status(), "pica: STOP VSH_ENTRYPOINT (0x2BA) frame 0"));
    for (GLuint reg = 0; reg < 16; ++reg) {
      glGetVertexAttribiv(reg, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &on);
      CHECK((on != GL_FALSE) == (reg == 4 || reg == 3 || reg == 1));
    }
    CHECK(array_at(4, 3, GL_FLOAT, 12, p.vertex_offset(0), p.vertex_buffer(0)));
  }

  // A vertex array read from the colour buffer, which a draw (a clear here) and a FLUSH left
  // unwritten: it is written back first, so the array holds the cleared bytes.
  {
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(0x55 / 255.0f, 0x66 / 255.0f, 0x77 / 255.0f, 0x88 / 255.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    pica::Gpu h;
    h.set_renderer(&p);
    setup(h);
    put(h, 0x111, 1);
    put(h, 0x209, kColour - kBase);
    draw(h);
    CHECK(line_is(h.status(), "pica: STOP VSH_ENTRYPOINT (0x2BA) frame 0"));
    const uint8_t abgr[8] = {0x88, 0x77, 0x66, 0x55, 0x88, 0x77, 0x66, 0x55};
    uint8_t want[32];
    for (int i = 0; i < 4; ++i) memcpy(want + 8 * i, abgr, 8);
    CHECK(holds(GL_ARRAY_BUFFER, p.vertex_buffer(2), p.vertex_offset(2), want, 32));
  }

  // The streams. Draws of indices 0, 65535, 1 fetch 65536 vertices of each array
  // (786,432 bytes of buffer 0, 524,288 of buffer 2, both in FCRAM here): they go one after
  // another into the vertex stream until one would not fit, which starts again at 0 in new
  // storage; every draw's arrays hold their source's bytes, first and last.
  {
    const uint16_t wide[3] = {0, 65535, 1};
    memcpy(vram + (kBase + 0x200 - pica::kVramPhysical), wide, sizeof wide);
    const uint32_t a0 = 0x200000, a2 = 0x400000, n0 = 65536 * 12, n2 = 65536 * 8;
    for (uint32_t i = 0; i < n0; ++i) fcram[a0 + i] = uint8_t(i * 7 + 1);
    for (uint32_t i = 0; i < n2; ++i) fcram[a2 + i] = uint8_t(i * 5 + 3);
    uint32_t wraps = 0, last = 0;
    for (int k = 0; k < 14; ++k) {
      pica::Gpu h;
      h.set_renderer(&p);
      setup(h);
      put(h, 0x203, kFcram + a0 - kBase);
      put(h, 0x209, kFcram + a2 - kBase);
      put(h, 0x227, 0x80000200);
      put(h, 0x228, 3);
      draw(h);
      CHECK(line_is(h.status(), "pica: STOP VSH_ENTRYPOINT (0x2BA) frame 0"));
      const uint16_t rebased_wide[3] = {0, 65535, 1};
      CHECK(holds(GL_ELEMENT_ARRAY_BUFFER, p.index_buffer(), p.index_offset(), rebased_wide, 6));
      const uint32_t o0 = p.vertex_offset(0), o2 = p.vertex_offset(2);
      CHECK(holds(GL_ARRAY_BUFFER, p.vertex_buffer(0), o0, fcram + a0, 64));
      CHECK(holds(GL_ARRAY_BUFFER, p.vertex_buffer(0), o0 + n0 - 64, fcram + a0 + n0 - 64, 64));
      CHECK(holds(GL_ARRAY_BUFFER, p.vertex_buffer(2), o2 + n2 - 64, fcram + a2 + n2 - 64, 64));
      CHECK(o2 == o0 + n0);  // the draw's arrays in one store, one after the other (n0 % 4 == 0)
      CHECK(o2 + n2 <= pipeline::Pipeline::kStreamBytes);
      if (k > 0 && o0 < last) ++wraps;
      last = o0;
    }
    CHECK(wraps == 1);  // 14 draws of 1.31 MB: 16 MiB holds 12
  }

  // Memory outside VRAM and FCRAM stops, naming the register that put it there.
  {
    pica::Gpu h;
    h.set_renderer(&p);
    setup(h);
    put(h, 0x209, 0x0FFFFFF0);
    draw(h);
    CHECK(line_is(h.status(), "pica: STOP ATTRIBBUFFER2_OFFSET (0x209) frame 0"));
    pica::Gpu i;
    i.set_renderer(&p);
    setup(i);
    put(i, 0x227, 0x80600000);
    draw(i);
    CHECK(line_is(i.status(), "pica: STOP INDEXBUFFER_CONFIG (0x227) frame 0"));
  }

  // The register Targets::bind names: the colour buffer moved while the draw before changed it.
  {
    pica::Gpu h;
    h.set_renderer(&p);
    setup(h);
    put(h, 0x11D, (kColour + 0x4000) >> 3);
    draw(h);
    CHECK(line_is(h.status(), "pica: STOP COLORBUFFER_LOC (0x11D) frame 0"));
  }

  // Native resolution (targets.h, native_screens): a draw into the top screen's 480x400 pair,
  // held at 4/5 along x and 8/5 along y, gets its 16x16 viewport at (3, 7) at that scale, each
  // edge rounded per axis: x 2.4 -> 2 to 15.2 -> 15, y 11.2 -> 11 to 36.8 -> 37.
  {
    targets::native_screens = true;
    targets::Targets tn(vram);
    pipeline::Pipeline pn(tn, vram, fcram);
    pica::Gpu h;
    h.set_renderer(&pn);
    setup(h);
    const uint32_t dim = 1u << 24 | 399u << 12 | 480;
    put(h, 0x11E, dim);
    put(h, 0x06E, dim);
    put(h, 0x11D, 0x18100000 >> 3);
    put(h, 0x11C, 0x18200000 >> 3);
    put(h, 0x068, 7 << 16 | 3);
    draw(h);
    CHECK(line_is(h.status(), "pica: STOP VSH_ENTRYPOINT (0x2BA) frame 0"));
    CHECK(tn.bound_gl_width() == 384 && tn.bound_gl_height() == 640);
    GLint vp[4] = {};
    glGetIntegerv(GL_VIEWPORT, vp);
    if (!(vp[0] == 2 && vp[1] == 11 && vp[2] == 13 && vp[3] == 26))
      printf("native viewport %d %d %d %d\n", vp[0], vp[1], vp[2], vp[3]);
    CHECK(vp[0] == 2 && vp[1] == 11 && vp[2] == 13 && vp[3] == 26);
    targets::native_screens = false;
  }
  return pass("pipeline");
}
