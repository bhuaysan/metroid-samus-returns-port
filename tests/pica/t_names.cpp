// The register names in STOP lines: "pica: STOP <NAME> (0xNNN) frame <n>", the
// name from the saved 3dbrew page with GPUREG_ dropped; an id the page lists without a name, and
// an id past 0x2FF, print as "pica: STOP 0xNNN frame <n>". Truncated commands keep their text.
#include "pica_test.h"

// Writes `pre_val` to `pre_id`, then 1 to `id`, in frame `frame`; the line the list stops with.
static bool stops_with(uint32_t pre_id, uint32_t pre_val, uint32_t id, uint32_t frame,
                       const char* want) {
  pica::Gpu g;
  g.begin_frame(frame);
  const uint32_t w[] = {pre_val, hdr(pre_id, 0xF, 0, false), 1, hdr(id, 0xF, 0, false)};
  return line_is(g.submit(w, 4), want);
}

int main() {
  // Two triggers: GPUREG_FRAMEBUFFER_FLUSH (0x111) and GPUREG_DRAWELEMENTS (0x22F). (FINALIZE's
  // name is pinned by t_finalize: written as here, with 1, it ends the list.)
  CHECK(stops_with(0x041, 0, 0x111, 3, "pica: STOP FRAMEBUFFER_FLUSH (0x111) frame 3"));
  CHECK(stops_with(0x041, 0, 0x22F, 12, "pica: STOP DRAWELEMENTS (0x22F) frame 12"));
  // The immediate-mode id GPUREG_FIXEDATTRIB_DATA0 (0x233) while 0x232 holds 0xF.
  CHECK(stops_with(0x232, 0xF, 0x233, 5, "pica: STOP FIXEDATTRIB_DATA0 (0x233) frame 5"));
  // GPUREG_GAS_ACCMAX_FEEDBACK (0x125) in gas mode (0x100 bits 0-1 = 1).
  CHECK(stops_with(0x100, 1, 0x125, 6, "pica: STOP GAS_ACCMAX_FEEDBACK (0x125) frame 6"));
  // An id the page lists without a name (GPUREG_0070, a trigger): the id alone.
  CHECK(stops_with(0x041, 0, 0x070, 4, "pica: STOP 0x070 frame 4"));
  // Past the table: the id alone. A truncated command keeps its own text.
  CHECK(stops_with(0x041, 0, 0x300, 2, "pica: STOP 0x300 frame 2"));
  pica::Gpu t;
  t.begin_frame(1);
  const uint32_t lone[] = {1};
  CHECK(line_is(t.submit(lone, 1), "pica: STOP truncated command at word 0 frame 1"));
  return pass("names");
}
