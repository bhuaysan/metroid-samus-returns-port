// The fog (runtime/pica/fog.h) on register values we wrote: the fog table's transfer
// registers (FOG_LUT_INDEX, FOG_LUT_DATA0-7) and each of their stops, the fog registers decoded
// and what stops at which register, the reference evaluator's factor and colour worked out by
// hand at entry boundaries, between entries, past the ends and with Z flip, and the GLSL text.
#include <math.h>

#include "combiner.h"
#include "fog.h"
#include "pica_test.h"

namespace {

void set(pica::Gpu& g, uint32_t id, uint32_t value, uint32_t mask = 0xF) {
  const uint32_t w[] = {value, hdr(id, mask, 0, false)};
  g.submit(w, 2);
}

// A table entry: value and difference in 2048ths (fixed0.0.11, fixed1.1.11 two's complement).
constexpr uint32_t entry(int32_t value, int32_t diff) {
  return uint32_t(value) << 13 | (uint32_t(diff) & 0x1FFF);
}

// The whole table through INDEX 0 and DATA0: entry i has value 2047 - 16i
// and the difference -16 (the last: 2047 - 16 * 127 = 15, difference -15, so depth 1 reads 0).
void table(pica::Gpu& g) {
  set(g, 0x0E6, 0);
  for (int32_t i = 0; i < 128; ++i) set(g, 0x0E8, entry(2047 - 16 * i, i == 127 ? -15 : -16));
}

bool near(float got, float want) {
  if (fabsf(got - want) <= 1e-6f) return true;
  printf("got %.7f want %.7f\n", got, want);
  return false;
}

}  // namespace

int main() {
  // The transfer: INDEX sets the position, each DATA write stores an entry and moves on; the
  // eight DATA ids are the same queue.
  {
    pica::Gpu g;
    CHECK(!g.fog_table_complete());
    table(g);
    CHECK(g.status().stop == pica::Stop::kNone && g.fog_table_complete());
    CHECK(g.fog_table()[0] == entry(2047, -16) && g.fog_table()[127] == entry(15, -15));
    set(g, 0x0E6, 5);
    set(g, 0x0E8, 0x111111);
    set(g, 0x0EB, 0x222222);
    set(g, 0x0EF, 0x333333);
    CHECK(g.status().stop == pica::Stop::kNone);
    CHECK(g.fog_table()[4] == entry(2047 - 64, -16) && g.fog_table()[5] == 0x111111 &&
          g.fog_table()[6] == 0x222222 && g.fog_table()[7] == 0x333333 &&
          g.fog_table()[8] == entry(2047 - 128, -16));
    // Consecutive mode writes DATA0-DATA3 in one command: four entries.
    const uint32_t w[] = {0x0, hdr(0x0E6, 0xF, 0, false), 0xA, hdr(0x0E8, 0xF, 3, true), 0xB, 0xC,
                          0xD, 0};
    g.submit(w, 8);
    CHECK(g.status().stop == pica::Stop::kNone);
    CHECK(g.fog_table()[0] == 0xA && g.fog_table()[3] == 0xD && g.fog_table()[4] != 0xD);
    // A table written in part is not complete.
    pica::Gpu h;
    set(h, 0x0E6, 1);
    for (uint32_t i = 1; i < 128; ++i) set(h, 0x0E8, 0);
    CHECK(h.status().stop == pica::Stop::kNone && !h.fog_table_complete());
    set(h, 0x0E6, 0);
    set(h, 0x0E8, 0);
    CHECK(h.fog_table_complete());
  }

  // The transfer's stops: DATA before INDEX, past the end, bits 24-31, an index past 127, a
  // mask other than 0xF on either.
  {
    struct Case {
      uint32_t id, value, mask;
      const char* line;
    } cases[] = {
        {0x0E6, 0x80, 0xF, "pica: STOP FOG_LUT_INDEX (0x0E6) frame 0"},
        {0x0E6, 0x00, 0x1, "pica: STOP FOG_LUT_INDEX (0x0E6) frame 0"},
        {0x0E8, 0x01000000, 0xF, "pica: STOP FOG_LUT_DATA0 (0x0E8) frame 0"},
        {0x0EA, 0x0, 0x7, "pica: STOP FOG_LUT_DATA2 (0x0EA) frame 0"},
    };
    for (const Case& k : cases) {
      pica::Gpu g;
      set(g, 0x0E6, 0);
      set(g, k.id, k.value, k.mask);
      CHECK(line_is(g.status(), k.line));
    }
    pica::Gpu g;
    set(g, 0x0E8, 0);
    CHECK(line_is(g.status(), "pica: STOP FOG_LUT_DATA0 (0x0E8) frame 0"));
    pica::Gpu h;
    set(h, 0x0E6, 127);
    set(h, 0x0E9, 0);
    CHECK(h.status().stop == pica::Stop::kNone);
    set(h, 0x0E9, 0);
    CHECK(line_is(h.status(), "pica: STOP FOG_LUT_DATA1 (0x0E9) frame 0"));
  }

  // Decoding: off; mode 5 with the colour, Z flip and the table in 2048ths, the difference
  // signed; the buffer inputs beside it change nothing.
  {
    pica::Gpu g;
    pica::Fog f;
    CHECK(pica::fog_config(g, &f) == pica::kNumRegs && !f.on);
    set(g, 0x0E0, 0x00011100);  // Z flip and buffer inputs with fog off: off
    CHECK(pica::fog_config(g, &f) == pica::kNumRegs && !f.on);
    set(g, 0x0E0, 0x00001105);
    CHECK(pica::fog_config(g, &f) == 0x0E8);  // no table yet
    table(g);
    set(g, 0x0E6, 10);
    set(g, 0x0E8, entry(1024, 4095));  // the largest positive difference, 4095/2048
    set(g, 0x0E8, entry(0, -4096));    // the most negative, -2
    set(g, 0x0E1, 0x00804020);
    CHECK(pica::fog_config(g, &f) == pica::kNumRegs && f.on && !f.flip);
    CHECK(near(f.colour[0], 32 / 255.0f) && near(f.colour[1], 64 / 255.0f) &&
          near(f.colour[2], 128 / 255.0f));
    CHECK(near(f.lut[0][0], 2047 / 2048.0f) && near(f.lut[0][1], -16 / 2048.0f));
    CHECK(near(f.lut[10][0], 0.5f) && near(f.lut[10][1], 4095 / 2048.0f));
    CHECK(near(f.lut[11][0], 0) && near(f.lut[11][1], -2));
    CHECK(near(f.lut[127][0], 15 / 2048.0f) && near(f.lut[127][1], -15 / 2048.0f));
    set(g, 0x0E0, 0x00010005);
    CHECK(pica::fog_config(g, &f) == pica::kNumRegs && f.on && f.flip);
    set(g, 0x100, 0x00E40100);  // the colour operation and blend that leave the colour as it is
    set(g, 0x101, 0x01010000);
    CHECK(pica::fragment_ops(g) == pica::kNumRegs);
  }

  // What stops: linear fog, gas, an unlisted mode, the density source, unlisted bits, bits
  // 24-25, FOG_COLOR bits 24-31 with fog on (not with fog off); fragment_ops() names the same.
  {
    struct Case {
      uint32_t reg, value, stop;
    } cases[] = {{0x0E0, 0x1, 0x0E0},        {0x0E0, 0x7, 0x0E0},        {0x0E0, 0x3, 0x0E0},
                 {0x0E0, 0xD, 0x0E0},        {0x0E0, 0x15, 0x0E0},       {0x0E0, 0x00020005, 0x0E0},
                 {0x0E0, 0x01000005, 0x0E0}, {0x0E0, 0x80000000, 0x0E0}, {0x0E1, 0x01000000, 0x0E1}};
    for (const Case& k : cases) {
      pica::Gpu g;
      table(g);
      set(g, 0x0E0, 5);
      set(g, k.reg, k.value);
      pica::Fog f;
      CHECK(pica::fog_config(g, &f) == k.stop && pica::fragment_ops(g) == k.stop);
    }
    pica::Gpu g;
    set(g, 0x0E1, 0xFF000000);
    set(g, 0x0E0, 0x8);  // density source with fog off: off
    pica::Fog f;
    CHECK(pica::fog_config(g, &f) == pica::kNumRegs && !f.on);
  }

  // The evaluator, by hand on the table of table() (entry i: (2047 - 16i) / 2048, difference
  // -16/2048), fog colour (0.2, 0.4, 0.6), fragment colour (1, 0, 0.5, 0.25): factor k gives
  // RGB = colour * k + fog * (1 - k), alpha unchanged.
  {
    pica::Gpu g;
    table(g);
    set(g, 0x0E0, 5);
    set(g, 0x0E1, 0x00996633);  // 0x33 = 0.2 * 255, 0x66 = 0.4 * 255, 0x99 = 0.6 * 255
    pica::Fog f;
    CHECK(pica::fog_config(g, &f) == pica::kNumRegs);
    auto at = [&f](float depth, float k) {
      float c[4] = {1, 0, 0.5f, 0.25f};
      pica::fog_run(f, depth, c);
      return near(c[0], k + 0.2f * (1 - k)) && near(c[1], 0.4f * (1 - k)) &&
             near(c[2], 0.5f * k + 0.6f * (1 - k)) && near(c[3], 0.25f);
    };
    CHECK(at(0, 2047 / 2048.0f));                         // entry 0
    CHECK(at(-0.5f, 2047 / 2048.0f));                     // clamped to depth 0
    CHECK(at(1 / 128.0f, 2031 / 2048.0f));                // entry 1 exactly
    CHECK(at(1.5f / 128, (2047 - 16 - 8) / 2048.0f));     // half way into entry 1
    CHECK(at(0.5f, (2047 - 16 * 64) / 2048.0f));          // entry 64
    CHECK(at(127.25f / 128, (15 - 15 * 0.25f) / 2048.0f));  // into the last entry
    CHECK(at(1, 0));                                       // the last entry's end: 15 - 15
    CHECK(at(2, 0));                                       // clamped to depth 1
    set(g, 0x0E0, 0x00010005);  // Z flip: read at 1 - depth
    CHECK(pica::fog_config(g, &f) == pica::kNumRegs && f.flip);
    CHECK(at(1, 2047 / 2048.0f));
    CHECK(at(1 - 1.5f / 128, (2047 - 16 - 8) / 2048.0f));
    CHECK(at(0, 0));
    // A factor outside 0..1 is clamped: entry 0 value 2047 with difference +4095.
    set(g, 0x0E6, 0);
    set(g, 0x0E8, entry(2047, 4095));
    set(g, 0x0E0, 5);
    CHECK(pica::fog_config(g, &f) == pica::kNumRegs);
    CHECK(at(0.5f / 128, 1));
    // Fog off: the colour unchanged.
    set(g, 0x0E0, 0);
    CHECK(pica::fog_config(g, &f) == pica::kNumRegs);
    float c[4] = {1, 0, 0.5f, 0.25f};
    pica::fog_run(f, 0.5f, c);
    CHECK(c[0] == 1 && c[1] == 0 && c[2] == 0.5f && c[3] == 0.25f);
  }

  // The GLSL: with Combiner::fog the shader holds fog_glsl() and ends through pica_fog(); without
  // it neither.
  {
    pica::Gpu g;
    for (uint32_t i = 0; i < 6; ++i) set(g, pica::texenv_reg(i), i == 0 ? 0x0EEE0EEE : 0x0FFF0FFF);
    pica::Combiner c;
    CHECK(pica::combiner_config(g, &c) == pica::kNumRegs && !c.fog);
    pica::VshConfig v = {};
    char* src = nullptr;
    CHECK(pica::combiner_glsl(c, v, nullptr, &src) == pica::kNumRegs);
    CHECK(strstr(src, "pica_fog") == nullptr && strstr(src, "pica_colour = prev;") != nullptr);
    free(src);
    c.fog = true;
    CHECK(pica::combiner_glsl(c, v, nullptr, &src) == pica::kNumRegs);
    CHECK(strstr(src, pica::fog_glsl()) != nullptr &&
          strstr(src, "pica_colour = pica_fog(prev);") != nullptr &&
          strstr(src, "gl_FragCoord.z") != nullptr);
    free(src);
    // W-buffer mode: the clamped W depth is computed once from the position outputs and passed
    // to pica_fog, which does not read gl_FragCoord.z.
    pica::VshConfig wv = {};
    wv.outputs = 1;
    wv.position[0] = 0;
    wv.position[1] = 1;
    wv.position[2] = 2;
    wv.position[3] = 3;
    CHECK(pica::combiner_glsl(c, wv, nullptr, &src, 1, pica::kCountNone, true) == pica::kNumRegs);
    CHECK(strstr(src, "float pica_depth_w = clamp(pica_depth.x * pica_o0.z + pica_depth.y * pica_o0.w, 0.0, 1.0);") != nullptr &&
          strstr(src, "gl_FragDepth = pica_depth_w;") != nullptr &&
          strstr(src, "pica_colour = pica_fog(prev, pica_depth_w);") != nullptr &&
          strstr(src, "pica_fog(vec4 colour, float depth)") != nullptr &&
          strstr(src, "gl_FragCoord.z") == nullptr);
    free(src);
  }
  return pass("fog");
}
