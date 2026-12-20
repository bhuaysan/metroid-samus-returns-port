// The draw's registers (pica.h, draw_config): one synthetic DRAWELEMENTS (8-byte aligned base,
// 16-bit indices, a triangle list with GEOSTAGE bit 8, the RESTART_PRIMITIVE before it), decoded
// into a pica::Draw and handed to a
// renderer; every register draw_config() stops at; the fixed attributes and float24; the
// rules of RESTART_PRIMITIVE, VTX_FUNC, FIXEDATTRIB_INDEX and _DATAi. No GL, no memory.
#include "pica_test.h"

namespace {

void put(pica::Gpu& g, uint32_t id, uint32_t value, uint32_t mask = 0xF) {
  const uint32_t w[] = {value, hdr(id, mask, 0, false)};
  g.submit(w, 2);
}

// float24 of 1.0, -2.0, 0.5, 8.0 and -1.0: exponent bias 63, sign bit 23 (gbatek "Float24").
constexpr uint32_t kOne = 0x3F0000, kMinusTwo = 0xC00000, kHalf = 0x3E0000, kEight = 0x420000,
                   kMinusOne = 0xBF0000;

// Fixed attribute `i` = (x, y, z, w) as the three FIXEDATTRIB_DATA words of 3dbrew's layout.
void fixed(pica::Gpu& g, uint32_t i, uint32_t x, uint32_t y, uint32_t z, uint32_t w) {
  put(g, 0x232, i);
  put(g, 0x233, w << 8 | z >> 16);
  put(g, 0x234, (z & 0xFFFF) << 16 | y >> 8);
  put(g, 0x235, (y & 0xFF) << 24 | x);
}

// A 16x16 framebuffer; four attributes: 0 float x3 in buffer 0 (stride 12), 1 unsigned byte x4
// and 2 short x2 in buffer 2 (offsets 0 and 4, stride 8), 3 fixed; they feed v0, v3, v1, v2.
// Two triangles of 16-bit indices at offset 0x100; culling back faces; a 16x16 viewport at
// (-2, 3); the depth map scale -1, offset 0.5; DEPTH_COLOR_MASK 0x1F41.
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
    {0x040, 2}, {0x041, kEight}, {0x043, kEight}, {0x068, 3 << 16 | 0x3FE},
    {0x04C, 1}, {0x04D, kMinusOne}, {0x04E, kHalf}, {0x06D, 1}, {0x107, 0x1F41}};

void setup(pica::Gpu& g) {
  for (const auto& r : kSetup) put(g, r[0], r[1]);
  fixed(g, 3, kOne, kMinusTwo, kHalf, 0);
}

// A renderer that keeps the last draw and draws nothing.
struct Recorder final : pica::Renderer {
  pica::Draw last = {};
  int draws = 0;
  uint32_t name = pica::kNumRegs;  // a register to stop at, or kNumRegs to go on
  bool flush(const pica::Gpu&, uint32_t*) override { return true; }
  bool invalidate(const pica::Gpu&, uint32_t*) override { return true; }
  bool draw(const pica::Gpu&, const pica::Draw& d, uint32_t* stop) override {
    last = d;
    ++draws;
    *stop = name;
    return name == pica::kNumRegs;
  }
};

// A renderer that does not draw (the base class's draw).
struct NoDraw final : pica::Renderer {
  bool flush(const pica::Gpu&, uint32_t*) override { return true; }
  bool invalidate(const pica::Gpu&, uint32_t*) override { return true; }
};

// The STOP line of a draw after `setup` and one more write of `value` to `id`.
bool draw_stops(uint32_t id, uint32_t value, const char* want) {
  pica::Gpu g;
  Recorder r;
  g.set_renderer(&r);
  g.begin_frame(2);
  setup(g);
  put(g, id, value);
  put(g, 0x25F, 1);
  put(g, 0x22F, 1);
  if (!line_is(g.status(), want)) {
    char buf[96];
    printf("0x%03X = 0x%08X: %s\n", id, value, pica::format_stop(g.status(), buf, sizeof buf));
    return false;
  }
  return r.draws == 0;
}

}  // namespace

int main() {
  // float24.
  CHECK(pica::f24(kOne) == 1.0f && pica::f24(kMinusTwo) == -2.0f && pica::f24(kHalf) == 0.5f);
  CHECK(pica::f24(0x3F8000) == 1.5f && pica::f24(0x46E000) == 240.0f && pica::f24(0) == 0.0f);
  CHECK(pica::f24(0x00FFFF) == 0.0f && pica::f24(0x7F0000) > 1e38f && pica::f24(0xFF0000) < -1e38f);

  // The draw, decoded.
  pica::Gpu g;
  Recorder r;
  g.set_renderer(&r);
  setup(g);
  put(g, 0x25F, 1);
  put(g, 0x22F, 1);
  put(g, 0x231, 1);  // VTX_FUNC after the draw
  CHECK(g.status().stop == pica::Stop::kNone && r.draws == 1);
  const pica::Draw& d = r.last;
  CHECK(d.primitive == pica::Primitive::kTriangles && d.index_addr == kBase + 0x100 && d.count == 6);
  CHECK(d.attributes == 4);
  CHECK(!d.attr[0].fixed && d.attr[0].reg == 0 && d.attr[0].type == 3 && d.attr[0].size == 3 &&
        d.attr[0].buffer == 0 && d.attr[0].offset == 0);
  CHECK(!d.attr[1].fixed && d.attr[1].reg == 3 && d.attr[1].type == 1 && d.attr[1].size == 4 &&
        d.attr[1].buffer == 2 && d.attr[1].offset == 0);
  CHECK(!d.attr[2].fixed && d.attr[2].reg == 1 && d.attr[2].type == 2 && d.attr[2].size == 2 &&
        d.attr[2].buffer == 2 && d.attr[2].offset == 4);
  CHECK(d.attr[3].fixed && d.attr[3].reg == 2 && d.attr[3].value[0] == 1.0f &&
        d.attr[3].value[1] == -2.0f && d.attr[3].value[2] == 0.5f && d.attr[3].value[3] == 0.0f);
  CHECK(d.buffer[0].used && d.buffer[0].addr == kBase + 0x10 && d.buffer[0].stride == 12);
  CHECK(!d.buffer[1].used && d.buffer[2].used && d.buffer[2].addr == kBase + 0x20 &&
        d.buffer[2].stride == 8);
  for (int b = 3; b < 12; ++b) CHECK(!d.buffer[b].used);
  CHECK(d.cull == 2 && d.viewport_x == -2 && d.viewport_y == 3 && d.viewport_w == 16 &&
        d.viewport_h == 16);
  CHECK(d.depth_scale == -1.0f && d.depth_offset == 0.5f && !d.w_buffer);
  CHECK(d.depth_test && d.depth_func == 4 && d.depth_write);
  CHECK(d.colour_write[0] && d.colour_write[1] && d.colour_write[2] && d.colour_write[3]);
  uint32_t xyzw[4];
  CHECK(g.fixed_attribute(3, xyzw) && xyzw[0] == kOne && xyzw[1] == kMinusTwo && !g.fixed_attribute(4, xyzw));

  // The write enables gate the masks; with the depth map off, depth = -z / w (scale -1, offset 0);
  // a fixed attribute that an array names is the array's; padding components move the offset.
  {
    pica::Gpu h;
    Recorder q;
    h.set_renderer(&q);
    setup(h);
    put(h, 0x113, 0);
    put(h, 0x115, 0);
    put(h, 0x107, 0x0C10);
    put(h, 0x04C, 0);
    put(h, 0x202, 0x300E0000);                // attributes 1-3 fixed: 1 and 2 still arrays
    put(h, 0x20A, 0x2C1), put(h, 0x20B, 0x300C0000);  // buffer 2: 1, 4 bytes padding, 2
    put(h, 0x25F, 1);
    put(h, 0x22F, 1);
    CHECK(h.status().stop == pica::Stop::kNone && q.draws == 1);
    const pica::Draw& e = q.last;
    CHECK(!e.depth_test && e.depth_func == 1 && !e.depth_write);
    CHECK(!e.colour_write[0] && !e.colour_write[2] && !e.colour_write[3]);
    CHECK(e.depth_scale == -1.0f && e.depth_offset == 0.0f);
    CHECK(!e.attr[1].fixed && !e.attr[2].fixed && e.attr[2].offset == 8 && e.buffer[2].stride == 12);
  }
  // A short after one byte is aligned to 2 bytes, a float after a short to 4.
  {
    pica::Gpu h;
    Recorder q;
    h.set_renderer(&q);
    setup(h);
    put(h, 0x201, 0x016F);                    // 0 float x4, 1 short x2, 2 unsigned byte x1
    put(h, 0x203, 0x10), put(h, 0x204, 0x012), put(h, 0x205, 0x30180000);  // 2, 1, 0: stride 24
    put(h, 0x20B, 0);                         // buffer 2 unused
    put(h, 0x25F, 1);
    put(h, 0x22F, 1);
    CHECK(h.status().stop == pica::Stop::kNone && q.draws == 1);
    CHECK(q.last.attr[2].offset == 0 && q.last.attr[1].offset == 2 && q.last.attr[0].offset == 8);
    CHECK(q.last.attr[0].size == 4 && q.last.attr[1].type == 2 && q.last.attr[2].type == 1);
  }

  // A triangle strip: with the RESTART_PRIMITIVE before it, drawn; without one it stops, naming
  // the restart (the strip before it would go on).
  {
    pica::Gpu h;
    Recorder q;
    h.set_renderer(&q);
    setup(h);
    put(h, 0x25E, 0x106), put(h, 0x229, 0), put(h, 0x253, 0), put(h, 0x228, 4);
    put(h, 0x25F, 1);
    put(h, 0x22F, 1);
    CHECK(h.status().stop == pica::Stop::kNone && q.last.primitive == pica::Primitive::kTriangleStrip);
    put(h, 0x22F, 1);
    CHECK(line_is(h.status(), "pica: STOP RESTART_PRIMITIVE (0x25F) frame 0") && q.draws == 1);
  }

  // Every register draw_config() stops at.
  CHECK(draw_stops(0x25E, 0x006, "pica: STOP PRIMITIVE_CONFIG (0x25E) frame 2"));
  CHECK(draw_stops(0x25E, 0x206, "pica: STOP PRIMITIVE_CONFIG (0x25E) frame 2"));
  CHECK(draw_stops(0x25E, 0x10306, "pica: STOP PRIMITIVE_CONFIG (0x25E) frame 2"));
  CHECK(draw_stops(0x229, 0x000, "pica: STOP GEOSTAGE_CONFIG (0x229) frame 2"));
  CHECK(draw_stops(0x253, 0x101, "pica: STOP GEOSTAGE_CONFIG2 (0x253) frame 2"));
  CHECK(draw_stops(0x245, 1, "pica: STOP START_DRAW_FUNC0 (0x245) frame 2"));
  CHECK(draw_stops(0x227, 0x00000100, "pica: STOP INDEXBUFFER_CONFIG (0x227) frame 2"));
  CHECK(draw_stops(0x227, 0x80000101, "pica: STOP INDEXBUFFER_CONFIG (0x227) frame 2"));
  CHECK(draw_stops(0x228, 4, "pica: STOP NUMVERTICES (0x228) frame 2"));
  CHECK(draw_stops(0x228, 0, "pica: STOP NUMVERTICES (0x228) frame 2"));
  CHECK(draw_stops(0x200, (kBase >> 3) | 1, "pica: STOP ATTRIBBUFFERS_LOC (0x200) frame 2"));
  CHECK(draw_stops(0x242, 2, "pica: STOP VSH_NUM_ATTR (0x242) frame 2"));
  CHECK(draw_stops(0x2B9, 0xA0000002, "pica: STOP VSH_INPUTBUFFER_CONFIG (0x2B9) frame 2"));
  CHECK(draw_stops(0x203, 0x10000010, "pica: STOP ATTRIBBUFFER0_OFFSET (0x203) frame 2"));
  CHECK(draw_stops(0x205, 0x100D0000, "pica: STOP ATTRIBBUFFER0_CONFIG2 (0x205) frame 2"));
  CHECK(draw_stops(0x205, 0x110C0000, "pica: STOP ATTRIBBUFFER0_CONFIG2 (0x205) frame 2"));
  CHECK(draw_stops(0x204, 0x4, "pica: STOP ATTRIBBUFFER0_CONFIG1 (0x204) frame 2"));
  CHECK(draw_stops(0x20A, 0x01, "pica: STOP ATTRIBBUFFER2_CONFIG1 (0x20A) frame 2"));
  CHECK(draw_stops(0x202, 0x30000000, "pica: STOP ATTRIBBUFFERS_FORMAT_HIGH (0x202) frame 2"));
  CHECK(draw_stops(0x202, 0xC0080000, "pica: STOP ATTRIBBUFFERS_FORMAT_HIGH (0x202) frame 2"));
  CHECK(draw_stops(0x2BB, 0x2100, "pica: STOP VSH_ATTRIBUTES_PERMUTATION_LOW (0x2BB) frame 2"));
  CHECK(draw_stops(0x040, 3, "pica: STOP FACECULLING_CONFIG (0x040) frame 2"));  // not on 3dbrew
  CHECK(draw_stops(0x040, 4, "pica: STOP FACECULLING_CONFIG (0x040) frame 2"));
  CHECK(draw_stops(0x041, 0x41F000, "pica: STOP VIEWPORT_WIDTH (0x041) frame 2"));
  CHECK(draw_stops(0x043, 0, "pica: STOP VIEWPORT_HEIGHT (0x043) frame 2"));
  CHECK(draw_stops(0x068, 0x400, "pica: STOP VIEWPORT_XY (0x068) frame 2"));
  CHECK(draw_stops(0x04C, 2, "pica: STOP DEPTHMAP_TRANSFORM_ENABLE (0x04C) frame 2"));
  CHECK(draw_stops(0x04E, 0x1000000, "pica: STOP DEPTHMAP_OFFSET (0x04E) frame 2"));
  CHECK(draw_stops(0x06D, 2, "pica: STOP DEPTHMAP_MODE (0x06D) frame 2"));
  {  // DEPTHMAP_MODE 0 (W-buffer) is accepted; the draw carries the mode.
    pica::Gpu h;
    Recorder q;
    h.set_renderer(&q);
    setup(h);
    put(h, 0x06D, 0);
    put(h, 0x25F, 1);
    put(h, 0x22F, 1);
    CHECK(h.status().stop == pica::Stop::kNone && q.draws == 1 && q.last.w_buffer);
  }
  CHECK(draw_stops(0x107, 0x1F43, "pica: STOP DEPTH_COLOR_MASK (0x107) frame 2"));
  CHECK(draw_stops(0x115, 3, "pica: STOP DEPTHBUFFER_WRITE (0x115) frame 2"));
  CHECK(draw_stops(0x114, 1, "pica: STOP DEPTHBUFFER_READ (0x114) frame 2"));
  CHECK(draw_stops(0x117, 0, "pica: STOP COLORBUFFER_FORMAT (0x117) frame 2"));
  {  // a fixed attribute never written
    pica::Gpu h;
    Recorder q;
    h.set_renderer(&q);
    for (const auto& reg : kSetup) put(h, reg[0], reg[1]);
    put(h, 0x22F, 1);
    CHECK(line_is(h.status(), "pica: STOP FIXEDATTRIB_DATA0 (0x233) frame 0") && q.draws == 0);
  }

  // DRAWELEMENTS: value 1 and mask 0xF draw; anything else, and a draw without a renderer or with
  // one that does not draw, stops at it; a renderer's own register is kept.
  CHECK(draw_stops(0x22F, 0, "pica: STOP DRAWELEMENTS (0x22F) frame 2"));  // the 0 stops first
  {
    pica::Gpu h;
    Recorder q;
    h.set_renderer(&q);
    setup(h);
    put(h, 0x22F, 1, 0x7);
    CHECK(line_is(h.status(), "pica: STOP DRAWELEMENTS (0x22F) frame 0") && q.draws == 0);
    pica::Gpu n;
    NoDraw nd;
    n.set_renderer(&nd);
    setup(n);
    put(n, 0x22F, 1);
    CHECK(line_is(n.status(), "pica: STOP DRAWELEMENTS (0x22F) frame 0"));
    pica::Gpu o;
    Recorder p;
    p.name = 0x111;
    o.set_renderer(&p);
    setup(o);
    put(o, 0x22F, 1);
    CHECK(line_is(o.status(), "pica: STOP FRAMEBUFFER_FLUSH (0x111) frame 0") && p.draws == 1);
  }

  // RESTART_PRIMITIVE and VTX_FUNC: 1 with mask 0xF goes on; another value or mask stops.
  const uint32_t writes[][3] = {{0x25F, 0, 0xF}, {0x25F, 1, 0x1}, {0x231, 2, 0xF}, {0x231, 1, 0x3}};
  for (const auto& w : writes) {
    pica::Gpu h;
    put(h, w[0], 1);
    CHECK(h.status().stop == pica::Stop::kNone);
    put(h, w[0], w[1], w[2]);
    CHECK(h.status().stop == pica::Stop::kRegister && h.status().id == w[0]);
  }

  // FIXEDATTRIB_INDEX and _DATAi: a fourth word, a new index while a value is partly written, an
  // index of 12, and a mask other than 0xF stop.
  {
    pica::Gpu h;
    fixed(h, 0, 1, 2, 3, 4);
    put(h, 0x234, 5);
    CHECK(line_is(h.status(), "pica: STOP FIXEDATTRIB_DATA1 (0x234) frame 0"));
    pica::Gpu i;
    put(i, 0x232, 1), put(i, 0x233, 1), put(i, 0x232, 2);
    CHECK(line_is(i.status(), "pica: STOP FIXEDATTRIB_INDEX (0x232) frame 0"));
    pica::Gpu j;
    put(j, 0x232, 12), put(j, 0x235, 1);
    CHECK(line_is(j.status(), "pica: STOP FIXEDATTRIB_DATA2 (0x235) frame 0"));
    pica::Gpu k;
    put(k, 0x232, 1), put(k, 0x233, 1, 0x7);
    CHECK(line_is(k.status(), "pica: STOP FIXEDATTRIB_DATA0 (0x233) frame 0"));
  }
  return pass("draw");
}
