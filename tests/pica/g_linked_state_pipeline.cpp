// The linked programs through pipeline::Pipeline (runtime/pica/replay/pipeline.h) against state
// from outside one draw sequence:
// - the program in use changed by someone else between frames (the app's present) and
//   Pipeline::forget_gl_state() called, as replay.cpp's one_frame does: the next draw of the
//   same linked program puts it in use again, it is not skipped as "already in use";
// - a binary directory holding a linked pair's binary of one vertex program, then a process whose
//   vertex program differs (other GLSL) but whose GL objects may carry the same names: its pair
//   is linked from source, not loaded from the stale binary, and drawn where its own program
//   puts it;
// - a binary directory holding only the separable stage programs of the same draws (lever off):
//   the linked pairs are linked from source, never loaded from those files, and draw the same
//   picture as the separable path.
#include <GLES3/gl32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "combiner.h"
#include "egl.h"
#include "fshader.h"
#include "pipeline.h"
#include "vsh_test.h"
#include "vshader.h"

using namespace vt;

namespace {

uint8_t vram[pica::kVramBytes];
uint8_t fcram[pipeline::Pipeline::kFcramBytes];
constexpr uint32_t kColour = 0x18020000, kDepth = 0x18100000;
constexpr uint32_t kW = 240, kH = 320;

uint32_t f24(float f) {
  uint32_t b;
  memcpy(&b, &f, 4);
  if ((b & 0x7FFFFFFF) == 0) return 0;
  return (b >> 31) << 23 | (((b >> 23) & 0xFF) - 127 + 63) << 16 | ((b >> 7) & 0xFFFF);
}

// The setup: vertex program ADD o0, c<at>, v0; MOV o1, v1; END: one quad 8 pixels wide
// in the first 12-pixel cell of a 240x320 RGBA8 buffer moved by c<at>, its vertex colour red;
// stage 0 Replace of the constant `constant`; blend One, Zero; no depth test or write.
void setup(pica::Gpu& g, pipeline::Pipeline& p, uint32_t at, uint32_t constant) {
  const uint32_t regs[][2] = {
      {0x117, 0x2}, {0x116, 0x3}, {0x11B, 0}, {0x11E, 1u << 24 | (kH - 1) << 12 | kW},
      {0x06E, 1u << 24 | (kH - 1) << 12 | kW}, {0x11D, kColour >> 3}, {0x11C, kDepth >> 3},
      {0x112, 0xF}, {0x113, 0xF}, {0x114, 0x2}, {0x115, 0x2},
      {0x25E, 0x306}, {0x229, 0x100}, {0x253, 0x100}, {0x227, 0x80000100}, {0x228, 6},
      {0x200, 0x18010000 >> 3}, {0x201, 0xFF}, {0x202, 0x10000000}, {0x242, 1}, {0x2B9, 0xA0000001},
      {0x203, 0x200}, {0x204, 0x10}, {0x205, 0x20200000}, {0x2BB, 0x10},
      {0x041, f24(float(kW) / 2)}, {0x043, f24(float(kH) / 2)}, {0x04C, 0}, {0x06D, 1},
      {0x107, 0x0F00}, {0x100, 0x00E40100}, {0x101, 0x01010000}};
  g.set_renderer(&p);
  for (const auto& r : regs) put(g, r[0], r[1]);
  const uint32_t code[] = {f1(kAdd, o(0), c(at), v(0), 0), f1(kMov, o(1), v(1), 0, 0), kEnd};
  const uint32_t d = desc(kAll);
  load(g, code, 3, &d, 1);
  uniform(g, 3, 0, 0, 0, 1);
  config(g, 0, 0, 2, kMap);
  for (uint32_t i = 1; i < 6; ++i) {
    const uint32_t b = pica::texenv_reg(i), v[5] = {0x0FFF0FFF, 0, 0, 0, 0};
    for (uint32_t k = 0; k < 5; ++k) put(g, b + k, v[k]);
  }
  const uint32_t s = pica::texenv_reg(0);
  put(g, s, 0x000E000Eu);
  put(g, s + 2, 0);
  put(g, s + 3, constant);
  const uint16_t index[6] = {0, 1, 2, 0, 2, 3};
  const float x0 = -1.0f + 4.25f / 120.0f, x1 = -1.0f + 12.25f / 120.0f;
  const float y0 = -1.0f + 4.25f / 160.0f, y1 = -1.0f + 12.25f / 160.0f;
  const float xs[4] = {x0, x1, x1, x0}, ys[4] = {y0, y0, y1, y1};
  float vertex[4][8];
  for (uint32_t k = 0; k < 4; ++k) {
    const float vx[8] = {xs[k], ys[k], -0.5f, 1, 1, 0, 0, 1};
    memcpy(vertex[k], vx, sizeof vx);
  }
  memcpy(vram + (0x18010100 - pica::kVramPhysical), index, sizeof index);
  memcpy(vram + (0x18010200 - pica::kVramPhysical), vertex, sizeof vertex);
}

// c<at> puts the quad into cell `cell` (20 a row); the other of c20/c21 is 0.
void place(pica::Gpu& g, uint32_t at, uint32_t cell) {
  uniform(g, at, float(cell % 20) * 24.0f / 240.0f, float(cell / 20) * 24.0f / 320.0f, 0, 0);
  uniform(g, at == 20 ? 21 : 20, 0, 0, 0, 0);
}

void draw(pica::Gpu& g) {
  put(g, 0x25F, 1);
  put(g, 0x22F, 1);
}

uint32_t pixel(const uint8_t* px, uint32_t cell) {
  const uint32_t x = 8 + 12 * (cell % 20), y = 8 + 12 * (cell / 20);
  uint32_t got;
  memcpy(&got, px + 4 * (y * kW + x), 4);
  return got;
}

uint8_t* read_buffer() {
  uint8_t* px = static_cast<uint8_t*>(malloc(size_t(kW) * kH * 4));
  glReadPixels(0, 0, GLsizei(kW), GLsizei(kH), GL_RGBA, GL_UNSIGNED_BYTE, px);
  return px;
}

// A program that draws nothing (its one vertex outside the clip volume): what an app's own
// program in use would be after its present.
GLuint other_program() {
  const char* vs_src = "#version 300 es\nvoid main() { gl_Position = vec4(4.0, 4.0, 4.0, 1.0); }\n";
  const char* fs_src =
      "#version 300 es\nprecision mediump float;\nout vec4 o;\nvoid main() { o = vec4(1.0); }\n";
  const GLuint vs = glCreateShader(GL_VERTEX_SHADER), fs = glCreateShader(GL_FRAGMENT_SHADER);
  glShaderSource(vs, 1, &vs_src, nullptr);
  glCompileShader(vs);
  glShaderSource(fs, 1, &fs_src, nullptr);
  glCompileShader(fs);
  const GLuint p = glCreateProgram();
  glAttachShader(p, vs);
  glAttachShader(p, fs);
  glLinkProgram(p);
  glDeleteShader(vs);
  glDeleteShader(fs);
  GLint ok = GL_FALSE;
  glGetProgramiv(p, GL_LINK_STATUS, &ok);
  return ok == GL_TRUE ? p : 0;
}

// Cells 0-4 in `constant` with the vertex program reading c<at>, the lever as given; the buffer
// (malloc'd) or nullptr.
uint8_t* five(bool linked, uint32_t at, uint32_t constant) {
  pipeline::levers = linked ? 0 : pipeline::kLeverSeparable;
  targets::Targets tg(vram);
  pipeline::Pipeline p(tg, vram, fcram);
  p.hold_repeats();
  pica::Gpu g;
  setup(g, p, at, constant);
  bool ok = true;
  for (uint32_t i = 0; i < 5 && ok; ++i) {
    place(g, at, i);
    draw(g);
    ok = g.status().stop == pica::Stop::kNone;
  }
  ok = ok && p.draw_held() && glGetError() == GL_NO_ERROR;
  uint8_t* px = read_buffer();
  pipeline::levers = 0;
  if (!ok) {
    free(px);
    return nullptr;
  }
  return px;
}

uint32_t g_links = 0;

}  // namespace

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);

  // 1. Two "frames" of one linked program: between them another program is put in use and the
  // pipeline told to forget the GL state (replay.cpp one_frame). The second frame's draw is drawn
  // with the pipeline's program, in its colour.
  {
    const GLuint other = other_program();
    CHECK(other != 0);
    pipeline::levers = 0;  // the default: linked programs
    {
      targets::Targets tg(vram);
      pipeline::Pipeline p(tg, vram, fcram);
      p.hold_repeats();
      pica::Gpu g;
      setup(g, p, 20, 0xFF00FF00u);
      place(g, 20, 0);
      draw(g);
      bool ok = g.status().stop == pica::Stop::kNone && p.draw_held();
      // The app's present (between two frame records): its own program in use.
      glUseProgram(other);
      p.forget_gl_state();
      place(g, 20, 1);
      draw(g);
      ok = ok && g.status().stop == pica::Stop::kNone && p.draw_held();
      uint8_t* px = read_buffer();
      const uint32_t a = pixel(px, 0), b = pixel(px, 1);
      printf("forget: cell 0 %08x, cell 1 %08x (want ff00ff00 both)\n", a, b);
      CHECK(ok && a == 0xFF00FF00u && b == 0xFF00FF00u);
      free(px);
    }
    pipeline::levers = 0;
    glUseProgram(0);
    glDeleteProgram(other);
  }

  char dir[] = "/tmp/g_linked_state.XXXXXX";
  CHECK(mkdtemp(dir) != nullptr);
  fshader::set_binary_dir(dir);
  fshader::set_link_log([](const char* stage, uint64_t, uint64_t, double) {
    if (strcmp(stage, "linked") == 0) ++g_links;
  });

  // 2. A binary of the pair (vertex program reading c20, Replace) saved; then a process whose
  // vertex program reads c21 instead (other GLSL; its GL objects may get the same names): its
  // pair is linked from source and the quads stand where c21 puts them, not at cell 0.
  {
    g_links = 0;
    uint8_t* first = five(true, 20, 0xFF00FF00u);
    const uint32_t links_first = g_links;
    g_links = 0;
    uint8_t* second = five(true, 21, 0xFF00FF00u);
    const uint32_t links_second = g_links;
    CHECK(first != nullptr && second != nullptr);
    uint32_t wrong = 0;
    for (uint32_t i = 0; i < 5; ++i) wrong += pixel(second, i) != 0xFF00FF00u;
    printf("stale binary: %u then %u linked from source, %u of 5 cells wrong\n", links_first,
           links_second, wrong);
    CHECK(links_first >= 1 && links_second >= 1 && wrong == 0);
    free(first);
    free(second);
  }

  // 3. Only separable stage programs' binaries in a new directory (the same draws, lever off):
  // the lever's pairs are linked from source and draw what the lever off draws.
  char dir3[] = "/tmp/g_linked_state.XXXXXX";
  CHECK(mkdtemp(dir3) != nullptr);
  fshader::set_binary_dir(dir3);
  {
    g_links = 0;
    uint8_t* off = five(false, 20, 0xFFFF0000u);
    const uint32_t links_off = g_links;
    g_links = 0;
    uint8_t* on = five(true, 20, 0xFFFF0000u);
    const uint32_t links_on = g_links;
    CHECK(off != nullptr && on != nullptr);
    const bool same = memcmp(on, off, size_t(240) * 320 * 4) == 0;
    printf("separable binaries: %u linked pairs with the lever off, %u with it on; same %d\n",
           links_off, links_on, same);
    CHECK(links_off == 0 && links_on >= 1 && same && pixel(on, 4) == 0xFFFF0000u);
    free(off);
    free(on);
  }

  fshader::set_link_log(nullptr);
  fshader::set_binary_dir(nullptr);
  char cmd[64];
  snprintf(cmd, sizeof cmd, "rm -r %s %s", dir, dir3);
  CHECK(system(cmd) == 0);
  CHECK(glGetError() == GL_NO_ERROR);
  return pass("linked_state_pipeline");
}
