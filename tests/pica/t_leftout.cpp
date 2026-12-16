// Player mode at the processor (pica.h, Renderer::left_out): a DRAWELEMENTS whose draw would
// stop - at a register draw_config() names, or at what the renderer named - is left out when
// the renderer says so, and the list goes on with the next command; the register file keeps
// what was written. Without that answer (the default) the same draw stops as before. A
// DRAWELEMENTS write of another form, and any stop that is not a draw (a trigger register), stop
// whatever the renderer says. No GL, no memory.
#include <vector>

#include "pica_test.h"

namespace {

std::vector<uint32_t> g_list;
void put(uint32_t id, uint32_t value, uint32_t mask = 0xF) {
  g_list.push_back(value);
  g_list.push_back(hdr(id, mask, 0, false));
}

// t_draw's draw state (tests/pica/t_draw.cpp, kSetup and fixed attribute 3): a 16x16
// framebuffer, four attributes, a triangle list of 6 16-bit indices (pica.h, draw_config).
constexpr uint32_t kBase = 0x18010000;
const uint32_t kSetup[][2] = {
    {0x117, 0x2}, {0x116, 0x3}, {0x11B, 0}, {0x11E, 1u << 24 | 15 << 12 | 16},
    {0x06E, 1u << 24 | 15 << 12 | 16}, {0x11D, 0x18001000 >> 3}, {0x11C, 0x18003000 >> 3},
    {0x112, 0xF}, {0x113, 0xF}, {0x114, 0x2}, {0x115, 0x2},
    {0x25E, 0x306}, {0x229, 0x100}, {0x253, 0x100}, {0x245, 0},
    {0x227, 0x80000100}, {0x228, 6}, {0x200, kBase >> 3},
    {0x201, 0x06DB}, {0x202, 0x30080000}, {0x242, 3}, {0x2B9, 0xA0000003},
    {0x203, 0x10}, {0x204, 0x0}, {0x205, 0x100C0000},
    {0x209, 0x20}, {0x20A, 0x21}, {0x20B, 0x20080000},
    {0x2BB, 0x2130}, {0x2BC, 0},
    {0x040, 2}, {0x041, 0x420000}, {0x043, 0x420000}, {0x068, 3 << 16 | 0x3FE},
    {0x04C, 1}, {0x04D, 0xBF0000}, {0x04E, 0x3E0000}, {0x06D, 1}, {0x107, 0x1F41},
    // fixed attribute 3 = (1.0, -2.0, 0.5, 0) in FIXEDATTRIB_DATA's layout (t_draw, fixed())
    {0x232, 3}, {0x233, 0 << 8 | 0x3E0000 >> 16}, {0x234, (0x3E0000 & 0xFFFF) << 16 | 0xC00000 >> 8},
    {0x235, (0xC00000 & 0xFF) << 24 | 0x3F0000}};

void draw() {
  put(0x25F, 1);
  put(0x22F, 1);
}

// A renderer that counts its draws and refuses the ones `refuse` names (by their number from 1),
// naming `name`; `leave` is its answer to left_out(), whose questions it keeps.
struct Renderer final : pica::Renderer {
  int draws = 0, drawn = 0;
  uint32_t refuse = 0, name = 0x0C0;
  bool leave = false;
  std::vector<uint32_t> asked;
  bool flush(const pica::Gpu&, uint32_t*) override { return true; }
  bool invalidate(const pica::Gpu&, uint32_t*) override { return true; }
  bool draw(const pica::Gpu&, const pica::Draw&, uint32_t* stop) override {
    ++draws;
    if ((refuse >> draws & 1) != 0) {
      *stop = name;
      return false;
    }
    ++drawn;
    return true;
  }
  bool left_out(const pica::Gpu&, uint32_t stop) override {
    asked.push_back(stop);
    return leave;
  }
};

pica::Status run(pica::Gpu& g) {
  const pica::Status st = g.submit_list(g_list.data(), g_list.size());
  g_list.clear();
  return st;
}

}  // namespace

int main() {
  {  // draw 2 of 4 refused by the renderer: left out, draws 3 and 4 go on, the list ends ok
    pica::Gpu g;
    Renderer r;
    r.refuse = 1u << 2, r.leave = true;
    g.set_renderer(&r);
    g.begin_frame(5);
    for (const auto& w : kSetup) put(w[0], w[1]);
    for (int i = 0; i < 4; ++i) draw();
    put(0x010, 1);  // FINALIZE
    const pica::Status st = run(g);
    CHECK(st.stop == pica::Stop::kNone);
    CHECK(r.draws == 4 && r.drawn == 3);
    CHECK(r.asked.size() == 1 && r.asked[0] == 0x0C0);
    // and the next list of the next frame is processed too
    g.begin_frame(6);
    draw();
    put(0x010, 1);
    CHECK(run(g).stop == pica::Stop::kNone && r.draws == 5 && r.drawn == 4);
  }
  {  // the same without left_out's yes (the default): the draw stops, naming the register, and
     // nothing after it runs
    pica::Gpu g;
    Renderer r;
    r.refuse = 1u << 2;
    g.set_renderer(&r);
    g.begin_frame(5);
    for (const auto& w : kSetup) put(w[0], w[1]);
    for (int i = 0; i < 4; ++i) draw();
    put(0x010, 1);
    const pica::Status st = run(g);
    CHECK(st.stop == pica::Stop::kRegister && st.id == 0x0C0 && st.frame == 5);
    CHECK(line_is(st, "pica: STOP TEXENV0_SOURCE (0x0C0) frame 5"));
    CHECK(r.draws == 2 && r.drawn == 1);
  }
  {  // a stop draw_config() names (an index buffer format it has no implementation for): the
     // renderer is not given the draw, left_out is asked with that register; the register file
     // keeps the value, so the next draw is left out too, and one after it is rewritten draws
    pica::Gpu g;
    Renderer r;
    r.leave = true;
    g.set_renderer(&r);
    for (const auto& w : kSetup) put(w[0], w[1]);
    put(0x227, 0x00000100);  // INDEXBUFFER_CONFIG bit 31 clear: 8-bit indices (draw_config stops)
    draw();
    draw();
    put(0x227, 0x80000100);
    draw();
    put(0x010, 1);
    CHECK(run(g).stop == pica::Stop::kNone);
    CHECK(r.asked.size() == 2 && r.asked[0] == 0x227 && r.asked[1] == 0x227);
    CHECK(r.draws == 1 && r.drawn == 1 && g.reg(0x227) == 0x80000100);
  }
  {  // the vertex shader's stop as the renderer names it: asked with that id
    pica::Gpu g;
    Renderer r;
    r.refuse = 1u << 1, r.leave = true, r.name = pica::kVertexShader + 0x28;
    g.set_renderer(&r);
    for (const auto& w : kSetup) put(w[0], w[1]);
    draw();
    put(0x010, 1);
    CHECK(run(g).stop == pica::Stop::kNone && r.asked.size() == 1 &&
          r.asked[0] == pica::kVertexShader + 0x28);
  }
  {  // a DRAWELEMENTS of another form (value 2) is not a draw left out: it stops, not asked
    pica::Gpu g;
    Renderer r;
    r.leave = true;
    g.set_renderer(&r);
    for (const auto& w : kSetup) put(w[0], w[1]);
    put(0x25F, 1);
    put(0x22F, 2);
    put(0x010, 1);
    const pica::Status st = run(g);
    CHECK(st.stop == pica::Stop::kRegister && st.id == 0x22F && r.asked.empty());
  }
  {  // a trigger register with no implementation (GPUREG_CMDBUF_JUMP0, 0x23C) stops, not asked
    pica::Gpu g;
    Renderer r;
    r.leave = true;
    g.set_renderer(&r);
    put(0x23C, 1);
    draw();
    put(0x010, 1);
    const pica::Status st = run(g);
    CHECK(st.stop == pica::Stop::kRegister && st.id == 0x23C && r.asked.empty() && r.draws == 0);
  }
  return pass("leftout");
}
