// The named stop: a write to a trigger register ends processing with
// "pica: STOP <NAME> (0xNNN) frame <n>" (t_names); nothing after it is processed, in this list or a later one.
// Every id of 0x000-0x2FF is tried: the triggers listed here stop, whatever the value and the
// mask; every other id, the 11 without a name on the page among them, is stored and goes on,
// but for the vertex shader's registers that stop on a fresh Gpu (vsh_stops).
#include "pica_test.h"

// The trigger ids of runtime/pica/pica.cpp, written out again from the saved pages, and the
// draw's DRAWELEMENTS, VTX_FUNC and RESTART_PRIMITIVE, which stop on both writes
// of the loop below (value 0 with mask 0xF, value 1 with mask 0) and without a renderer.
static bool is_trigger(uint32_t id) {
  static const uint32_t r[][2] = {
      {0x010, 0x01F}, {0x063, 0x063}, {0x070, 0x07F}, {0x0FE, 0x0FF}, {0x110, 0x111},
      {0x127, 0x12F}, {0x1E0, 0x1FF}, {0x22E, 0x22F}, {0x231, 0x231}, {0x23C, 0x23D},
      {0x240, 0x241}, {0x246, 0x249}, {0x24B, 0x24F}, {0x258, 0x25D}, {0x25F, 0x27F},
      {0x28F, 0x28F}, {0x2EF, 0x2EF}};
  for (const auto& x : r)
    if (id >= x[0] && id <= x[1]) return true;
  return false;
}

// The vertex shader's registers that stop on a fresh Gpu (t_vsh tests their rules): a transfer
// register written with mask 0, a DATA register before its INDEX register, and
// VSH_INPUTBUFFER_CONFIG (0x2B9) with byte 3 written as 0 (not 0xA0); and FIXEDATTRIB_DATAi
// (0x233-0x235) before any FIXEDATTRIB_INDEX write (t_draw); and the fog table's
// FOG_LUT_INDEX (0x0E6) with mask 0 and FOG_LUT_DATA0-7 (0x0E8-0x0EF) before any INDEX write
// (t_fog); the lighting tables' the same, LIGHTING_LUT_INDEX (0x1C5) with mask 0 and
// LIGHTING_LUT_DATA0-7 (0x1C8-0x1CF) before any INDEX write (t_light_lut).
static bool vsh_stops(uint32_t id, bool mask0) {
  const bool transfer = id >= 0x2C0 && id <= 0x2DD && id != 0x2C9 && id != 0x2CA && id != 0x2D4;
  const bool data = transfer && id != 0x2C0 && id != 0x2CB && id != 0x2D5;
  const bool fog = (id == 0x0E6 && mask0) || (id >= 0x0E8 && id <= 0x0EF);
  const bool lut = (id == 0x1C5 && mask0) || (id >= 0x1C8 && id <= 0x1CF);
  return (transfer && mask0) || data || (id == 0x2B9 && !mask0) || (id >= 0x233 && id <= 0x235) ||
         fog || lut;
}

// A register stop of `id` in `frame`, with or without the name: the names themselves are pinned
// by t_names, so the loops here do not repeat the generated table.
static bool stop_of(const pica::Status& st, uint32_t id, uint32_t frame) {
  char buf[96], bare[48], named[48];
  pica::format_stop(st, buf, sizeof buf);
  snprintf(bare, sizeof bare, "0x%03X frame %u", id, frame);
  snprintf(named, sizeof named, "0x%03X) frame %u", id, frame);
  const size_t n = strlen(buf);
  auto ends = [&](const char* tail) {
    const size_t m = strlen(tail);
    return n > m && strcmp(buf + n - m, tail) == 0;
  };
  return st.stop == pica::Stop::kRegister && st.id == id && strncmp(buf, "pica: STOP ", 11) == 0 &&
         (ends(bare) || ends(named));
}

int main() {
  // A draw in frame 7: what comes before it is stored, what comes after it is not.
  pica::Gpu g;
  g.begin_frame(7);
  const uint32_t list[] = {1, hdr(0x041, 0xF, 0, false), 5, hdr(0x22F, 0xF, 0, false),
                           9, hdr(0x042, 0xF, 0, false)};
  const pica::Status s = g.submit(list, 6);
  CHECK(s.stop == pica::Stop::kRegister && s.id == 0x22F && s.frame == 7);
  CHECK(line_is(s, "pica: STOP DRAWELEMENTS (0x22F) frame 7"));
  CHECK(g.reg(0x041) == 1 && g.reg(0x042) == 0);
  // The trigger's own value is stored before the stop.
  CHECK(g.reg(0x22F) == 5 && g.written(0x22F) == 0xF);
  // A later list, in a later frame, is not processed, and the stop still names frame 7.
  g.begin_frame(8);
  const uint32_t later[] = {3, hdr(0x043, 0xF, 0, false)};
  CHECK(line_is(g.submit(later, 2), "pica: STOP DRAWELEMENTS (0x22F) frame 7"));
  CHECK(g.reg(0x043) == 0);

  // Inside one consecutive command: the parameter after the trigger (0x230) is not written.
  pica::Gpu c;
  c.begin_frame(4294967295u);
  const uint32_t run[] = {1, hdr(0x22F, 0xF, 1, true), 2, 0};
  CHECK(line_is(c.submit(run, 4), "pica: STOP DRAWELEMENTS (0x22F) frame 4294967295"));
  CHECK(c.reg(0x230) == 0);

  // Every id, once with mask 0xF and value 0, once with mask 0 and value 1.
  for (uint32_t id = 0; id < pica::kNumRegs; ++id) {
    for (uint32_t m = 0; m < 2; ++m) {
      pica::Gpu t;
      t.begin_frame(id);
      const uint32_t w[] = {m, hdr(id, m ? 0x0 : 0xF, 0, false)};
      const pica::Status st = t.submit(w, 2);
      if (is_trigger(id) || vsh_stops(id, m == 1)) {
        CHECK(stop_of(st, id, id));
      } else {
        CHECK(st.stop == pica::Stop::kNone && line_is(st, ""));
      }
    }
  }

  // GPUREG_TEXUNIT_CONFIG (0x080) bit 16 "Clear texture cache" goes on, with every mask the
  // draw sends it with (0xD, 0x1, 0x3, 0x4) and with 0xF and 0: runtime/pica keeps no texture
  // cache. Each write is stored under its mask, and the command after it is
  // processed.
  const uint32_t masks[] = {0xD, 0x1, 0x3, 0x4, 0xF, 0x0};
  for (uint32_t m : masks) {
    pica::Gpu u;
    u.begin_frame(2);
    const uint32_t clear[] = {0xA5A5A5A5, hdr(0x080, 0xF, 0, false), 0x00011007,
                              hdr(0x080, m, 0, false), 0x33, hdr(0x041, 0xF, 0, false)};
    const uint32_t keep = (m & 4) ? 0x00010000 : 0x00A50000;
    const uint32_t lo = ((m & 1) ? 0x07 : 0xA5) | ((m & 2) ? 0x1000 : 0xA500);
    const uint32_t hi = (m & 8) ? 0 : 0xA5000000;
    CHECK(u.submit(clear, 6).stop == pica::Stop::kNone && line_is(u.status(), ""));
    CHECK(u.reg(0x080) == (hi | keep | lo) && u.reg(0x041) == 0x33);
  }

  // Immediate-mode vertex submission: 0x233-0x235 stop while 0x232 holds 0xF in its low nibble,
  // whatever the value and mask; with another index they load a fixed attribute (three words).
  // The value is stored first.
  for (uint32_t id = 0x233; id <= 0x235; ++id) {
    pica::Gpu w;
    w.begin_frame(9);
    const uint32_t fixed[] = {0x5, hdr(0x232, 0xF, 0, false), 0x11, hdr(id, 0xF, 2, false), 0x11, 0x11};
    CHECK(w.submit(fixed, 6).stop == pica::Stop::kNone && w.reg(id) == 0x11);
    const uint32_t imm[] = {0xFFFFFFFF, hdr(0x232, 0x1, 0, false), 0x22, hdr(id, 0xF, 0, false),
                            0x33, hdr(0x041, 0xF, 0, false)};
    CHECK(stop_of(w.submit(imm, 6), id, 9));
    CHECK(w.reg(id) == 0x22 && w.reg(0x041) == 0);
    pica::Gpu z;  // mask 0 and value 0 stop too
    const uint32_t imm0[] = {0xF, hdr(0x232, 0xF, 0, false), 0, hdr(id, 0x0, 0, false)};
    CHECK(z.submit(imm0, 4).stop == pica::Stop::kRegister && z.status().id == id);
  }

  // GPUREG_GAS_ACCMAX_FEEDBACK (0x125): stops only while 0x100 bits 0-1 select gas mode (1).
  for (uint32_t mode = 0; mode < 4; ++mode) {
    pica::Gpu y;
    y.begin_frame(6);
    const uint32_t gas[] = {0x100 | mode, hdr(0x100, 0xF, 0, false), 0x7, hdr(0x125, 0xF, 0, false)};
    const pica::Status st = y.submit(gas, 4);
    if (mode == 1) {
      CHECK(line_is(st, "pica: STOP GAS_ACCMAX_FEEDBACK (0x125) frame 6") && y.reg(0x125) == 7);
    } else {
      CHECK(st.stop == pica::Stop::kNone && y.reg(0x125) == 7);
    }
  }
  return pass("stop");
}
