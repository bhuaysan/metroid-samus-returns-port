// The linked programs (runtime/pica/replay/fshader.h Program::linked) against state from outside
// one draw sequence:
// - a binary directory holding a linked pair's binary of one vertex program, then a process
//   whose vertex program differs (other GLSL) but whose GL objects may carry the same names: its
//   pair is linked from source, not loaded from the stale binary, and drawn where its own
//   program puts it;
// - a binary directory holding only the separable stage programs of the same draws: the linked
//   pair is linked from source, never loaded from those files, and draws the same picture as
//   the separable path.
#include <GLES3/gl32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "combiner.h"
#include "egl.h"
#include "fshader.h"
#include "fshader_test.h"
#include "vsh_test.h"
#include "vshader.h"

using namespace vt;

namespace {

// Vertex program ADD o0, c<at>, v0; MOV o1, v1; END: one quad 8 pixels wide in the first
// 12-pixel cell of a 240x320 RGBA8 buffer moved by c<at>, its vertex colour red; stage 0 Replace
// of the constant `constant`; stages 1-5 pass the previous stage's colour on.
void setup(pica::Gpu& g, uint32_t at, uint32_t constant) {
  const uint32_t code[] = {f1(kAdd, o(0), c(at), v(0), 0), f1(kMov, o(1), v(1), 0, 0), kEnd};
  const uint32_t d = desc(kAll);
  load(g, code, 3, &d, 1);
  config(g, 0, 0, 2, kMap);
  for (uint32_t i = 1; i < 6; ++i) {
    const uint32_t b = pica::texenv_reg(i), v[5] = {0x0FFF0FFF, 0, 0, 0, 0};
    for (uint32_t k = 0; k < 5; ++k) put(g, b + k, v[k]);
  }
  const uint32_t s = pica::texenv_reg(0);
  put(g, s, 0x000E000Eu);
  put(g, s + 2, 0);
  put(g, s + 3, constant);
}

// c<at> puts the quad into cell `cell` (20 a row); the other of c20/c21 is 0.
void place(pica::Gpu& g, uint32_t at, uint32_t cell) {
  uniform(g, at, float(cell % 20) * 24.0f / 240.0f, float(cell / 20) * 24.0f / 320.0f, 0, 0);
  uniform(g, at == 20 ? 21 : 20, 0, 0, 0, 0);
}

uint32_t pixel(const uint8_t* px, uint32_t cell) {
  const uint32_t x = 8 + 12 * (cell % 20), y = 8 + 12 * (cell / 20);
  uint32_t got;
  memcpy(&got, px + 4 * (y * ft::kW + x), 4);
  return got;
}

// Cells 0-4 in `constant` with the vertex program reading c<at>, linked or separable; the
// buffer (malloc'd) or nullptr.
uint8_t* five(bool linked, uint32_t at, uint32_t constant) {
  ft::Canvas canvas;
  if (!canvas.open()) return nullptr;
  vshader::Cache vc;
  fshader::Cache fc;
  vc.set_lazy(fshader::binary_dir_set());
  pica::Gpu g;
  setup(g, at, constant);
  pica::VshConfig v0;
  if (pica::vsh_config(g, &v0) != pica::kNumRegs) return nullptr;
  uint32_t shader = 0, inputs = 0;
  if (vc.get(g, v0, &shader, &inputs) != pica::kNumRegs) return nullptr;
  pica::Draw d = {};
  d.depth_scale = -1.0f;
  d.depth_offset = 0.0f;
  canvas.clear();
  bool ok = true;
  for (uint32_t i = 0; i < 5 && ok; ++i) {
    place(g, at, i);
    pica::VshConfig v;
    pica::Combiner c;
    fshader::Program p;
    if (pica::vsh_config(g, &v) != pica::kNumRegs ||
        pica::combiner_config(g, &c) != pica::kNumRegs ||
        fc.get(c, v, shader, nullptr, &p, 1, pica::kCountNone, &vc, linked) != pica::kNumRegs) {
      ok = false;
      break;
    }
    ok = canvas.draw(p, v, c, d);
  }
  uint8_t* px = canvas.read();
  if (!ok || glGetError() != GL_NO_ERROR) {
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

  char dir[] = "/tmp/g_linked_state.XXXXXX";
  CHECK(mkdtemp(dir) != nullptr);
  fshader::set_binary_dir(dir);
  fshader::set_link_log([](const char* stage, uint64_t, uint64_t, double) {
    if (strcmp(stage, "linked") == 0) ++g_links;
  });

  // 1. A binary of the pair (vertex program reading c20, Replace) saved; then a process whose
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

  // 2. Only separable stage programs' binaries in a new directory (the same draws, linked off):
  // the linked pair is linked from source and draws what the separable path draws.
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
    const bool same = memcmp(on, off, size_t(ft::kW) * ft::kH * 4) == 0;
    printf("separable binaries: %u linked pairs with linked off, %u with it on; same %d\n",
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
  return pass("linked_state");
}
