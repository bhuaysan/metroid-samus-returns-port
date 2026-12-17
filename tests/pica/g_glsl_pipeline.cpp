// The vertex shader's stops through pipeline::Pipeline (runtime/pica/replay/pipeline.h): a draw
// whose program the translation takes reaches the fragment stage; one that reads an input no
// attribute feeds stops at the permutation; an opcode without an implementation stops by name.
#include <GLES3/gl32.h>

#include "egl.h"
#include "pipeline.h"
#include "vsh_test.h"

using namespace vt;

namespace {

// The draw of g_pipeline, cut to what the pipeline reads: a 16x16 RGBA8/D24S8 target, a triangle
// list of 3 indices, one float x4 array at VRAM's 0x10000 feeding v0.
uint8_t vram[pica::kVramBytes];
uint8_t fcram[pipeline::Pipeline::kFcramBytes];
const uint32_t kSetup[][2] = {
    {0x117, 0x2}, {0x116, 0x3}, {0x11B, 0}, {0x11E, 1u << 24 | 15 << 12 | 16},
    {0x06E, 1u << 24 | 15 << 12 | 16}, {0x11D, 0x18020000 >> 3}, {0x11C, 0x18030000 >> 3},
    {0x112, 0xF}, {0x113, 0xF}, {0x114, 0x2}, {0x115, 0x2},
    {0x25E, 0x306}, {0x229, 0x100}, {0x253, 0x100}, {0x227, 0x80000100}, {0x228, 3},
    {0x200, 0x18010000 >> 3}, {0x201, 0xF}, {0x202, 0}, {0x242, 0}, {0x2B9, 0xA0000000},
    {0x203, 0x0}, {0x204, 0x0}, {0x205, 0x10100000}, {0x2BB, 0x0},
    {0x041, 0x420000}, {0x043, 0x420000}, {0x04C, 0}, {0x06D, 1}, {0x107, 0x1F41}};

void draw(pica::Gpu& g, pipeline::Pipeline& p, const uint32_t* code, uint32_t n) {
  g.set_renderer(&p);
  for (const auto& r : kSetup) put(g, r[0], r[1]);
  const uint32_t d = desc(kAll);
  load(g, code, n, &d, 1);
  config(g, 0, 0, 7, kMap);
  put(g, 0x25F, 1);
  put(g, 0x22F, 1);
}

}  // namespace

int main() {
  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);
  // The pipeline: a draw whose program the translation takes reaches the fragment stage, where
  // its combiner (stages of zeros: the primary colour) reads no texture, enabled or not, and the
  // colour operation, zero, selects a logic op (g_fragment draws on); one that reads an input
  // no attribute feeds stops at the permutation; an opcode without an implementation stops with
  // its line.
  targets::Targets tg(vram);
  pipeline::Pipeline p(tg, vram, fcram);
  const uint32_t mov[] = {f1(kMov, o(0), v(0), 0, 0), kEnd};
  pica::Gpu h;
  draw(h, p, mov, 2);
  CHECK(line_is(h.status(), "pica: STOP COLOR_OPERATION (0x100) frame 0"));
  CHECK(p.shaders().size() == 1);
  pica::Gpu k;
  put(k, 0x080, 0x11001);
  draw(k, p, mov, 2);
  CHECK(line_is(k.status(), "pica: STOP COLOR_OPERATION (0x100) frame 0"));
  CHECK(p.shaders().size() == 1);
  const uint32_t unfed[] = {f1(kMov, o(0), v(1), 0, 0), kEnd};
  pica::Gpu u;
  draw(u, p, unfed, 2);
  CHECK(line_is(u.status(), "pica: STOP VSH_ATTRIBUTES_PERMUTATION_LOW (0x2BB) frame 0"));
  const uint32_t dph[] = {f1(kMov, o(0), v(0), 0, 0), 0x03u << 26, kEnd};
  pica::Gpu s;
  draw(s, p, dph, 3);
  CHECK(line_is(s.status(), "pica: STOP vertex shader DPH (0x03) at word 1 frame 0"));
  CHECK(s.status().stop == pica::Stop::kVertexShader && p.shaders().size() == 2);
  CHECK(glGetError() == GL_NO_ERROR);
  return pass("glsl_pipeline");
}
