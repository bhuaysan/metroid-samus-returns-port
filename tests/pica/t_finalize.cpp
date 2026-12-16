// GPUREG_FINALIZE (0x010) ends a command list: a full-mask write of a
// non-zero value is the list's end; a value of 0, a partial mask, and anything after it in the
// list stop with "pica: STOP FINALIZE (0x010) frame <n>"; submit_list() stops a list that has
// no FINALIZE with "pica: STOP list without FINALIZE frame <n>".
#include "pica_test.h"

constexpr uint32_t kFin = 0x12345678;  // the finalize value

int main() {
  // A list that ends with FINALIZE, then a second one: both are processed, nothing stops.
  pica::Gpu g;
  g.begin_frame(5);
  const uint32_t a[] = {7, hdr(0x041, 0xF, 0, false), kFin, hdr(0x010, 0xF, 0, false)};
  CHECK(g.submit_list(a, 4).stop == pica::Stop::kNone && g.reg(0x041) == 7 && g.reg(0x010) == kFin);
  const uint32_t b[] = {8, hdr(0x042, 0xF, 0, false), 1, hdr(0x010, 0xF, 0, false)};
  CHECK(g.submit_list(b, 4).stop == pica::Stop::kNone && g.reg(0x042) == 8);
  // A third list without FINALIZE: the replay stops, naming it; submit() alone does not.
  const uint32_t c[] = {9, hdr(0x043, 0xF, 0, false)};
  CHECK(line_is(g.submit_list(c, 2), "pica: STOP list without FINALIZE frame 5"));
  CHECK(g.reg(0x043) == 9);
  pica::Gpu h;
  CHECK(h.submit(c, 2).stop == pica::Stop::kNone);

  // FINALIZE as the last parameter of a consecutive command (0x00E, 0x00F, 0x010) ends the list.
  pica::Gpu k;
  const uint32_t run[] = {1, hdr(0x00E, 0xF, 2, true), 2, kFin};
  CHECK(k.submit_list(run, 4).stop == pica::Stop::kNone && k.reg(0x00F) == 2);

  // A value of 0, a mask other than 0xF: stopped, the value stored first.
  const uint32_t values[][2] = {{0, 0xF}, {kFin, 0x7}, {kFin, 0xE}, {kFin, 0x0}};
  for (const auto& v : values) {
    pica::Gpu z;
    z.begin_frame(2);
    const uint32_t w[] = {v[0], hdr(0x010, v[1], 0, false)};
    CHECK(line_is(z.submit_list(w, 2), "pica: STOP FINALIZE (0x010) frame 2"));
  }

  // Anything after it stops, and is not written: a later command, a lone word, the next
  // parameter of the same consecutive command (0x010 then 0x011).
  pica::Gpu m;
  m.begin_frame(3);
  const uint32_t after[] = {kFin, hdr(0x010, 0xF, 0, false), 4, hdr(0x041, 0xF, 0, false)};
  CHECK(line_is(m.submit_list(after, 4), "pica: STOP FINALIZE (0x010) frame 3"));
  CHECK(m.reg(0x041) == 0);
  pica::Gpu n;
  const uint32_t lone[] = {kFin, hdr(0x010, 0xF, 0, false), 0};
  CHECK(line_is(n.submit_list(lone, 3), "pica: STOP FINALIZE (0x010) frame 0"));
  pica::Gpu q;
  const uint32_t pair[] = {kFin, hdr(0x010, 0xF, 1, true), 6, 0};
  CHECK(line_is(q.submit_list(pair, 4), "pica: STOP FINALIZE (0x010) frame 0"));
  CHECK(q.reg(0x011) == 0 && q.written(0x011) == 0);
  return pass("finalize");
}
