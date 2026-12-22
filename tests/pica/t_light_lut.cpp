// The lighting's lookup tables (runtime/pica/pica.cpp, lighting_lut) on register values we wrote:
// LIGHTING_LUT_INDEX picks the table and the entry, each LIGHTING_LUT_DATAi write stores an entry
// and moves on within its table (255 wraps to 0 of the same table), the eight DATA ids are one
// port; the tables keep what was written apart; each write the pages do not settle stops by
// name; and the tables are part of the renderer's state (save_state, load_state).
#include "pica_test.h"

namespace {

void set(pica::Gpu& g, uint32_t id, uint32_t value, uint32_t mask = 0xF) {
  const uint32_t w[] = {value, hdr(id, mask, 0, false)};
  g.submit(w, 2);
}

// Table `t` through INDEX (t, 0) and DATA0: entry i is `base` + i.
void table(pica::Gpu& g, uint32_t t, uint32_t base) {
  set(g, 0x1C5, t << 8);
  for (uint32_t i = 0; i < pica::kLightEntries; ++i) set(g, 0x1C8, base + i);
}

}  // namespace

int main() {
  // The transfer: tables apart, entries in order, INDEX's start honoured, the DATA ids one port,
  // a consecutive command several entries, the wrap within the table.
  {
    pica::Gpu g;
    for (uint32_t t = 0; t < pica::kLightTables; ++t) CHECK(g.lighting_table(t)[0] == 0);
    table(g, 0, 0x100000);
    table(g, 2, 0x200000);  // unlisted on the page: stored
    table(g, 23, 0x300000);
    CHECK(g.status().stop == pica::Stop::kNone);
    CHECK(g.lighting_table(0)[0] == 0x100000 && g.lighting_table(0)[255] == 0x1000FF);
    CHECK(g.lighting_table(2)[7] == 0x200007 && g.lighting_table(23)[255] == 0x3000FF);
    CHECK(g.lighting_table(1)[0] == 0 && g.lighting_table(22)[255] == 0);
    set(g, 0x1C5, 0x0105);  // table 1, entry 5
    set(g, 0x1C8, 0xAAAAAA);
    set(g, 0x1CB, 0xBBBBBB);
    set(g, 0x1CF, 0xCCCCCC);
    CHECK(g.status().stop == pica::Stop::kNone);
    CHECK(g.lighting_table(1)[4] == 0 && g.lighting_table(1)[5] == 0xAAAAAA &&
          g.lighting_table(1)[6] == 0xBBBBBB && g.lighting_table(1)[7] == 0xCCCCCC &&
          g.lighting_table(1)[8] == 0);
    const uint32_t w[] = {0x03FE, hdr(0x1C5, 0xF, 0, false), 0xD1, hdr(0x1C8, 0xF, 3, true),
                          0xD2, 0xD3, 0xD4, 0};
    g.submit(w, 8);  // table 3 from entry 254: 254, 255, then 0 and 1 of table 3, not table 4
    CHECK(g.status().stop == pica::Stop::kNone);
    CHECK(g.lighting_table(3)[254] == 0xD1 && g.lighting_table(3)[255] == 0xD2 &&
          g.lighting_table(3)[0] == 0xD3 && g.lighting_table(3)[1] == 0xD4 &&
          g.lighting_table(4)[0] == 0 && g.lighting_table(2)[0] == 0x200000);
    // The state: saved and loaded, the tables and the cursor with it.
    const size_t n = pica::Gpu::state_bytes();
    uint8_t* bytes = static_cast<uint8_t*>(malloc(n));
    CHECK(bytes != nullptr);
    g.save_state(bytes);
    pica::Gpu h;
    CHECK(h.load_state(bytes, n));
    CHECK(h.lighting_table(23)[128] == 0x300080 && h.lighting_table(3)[1] == 0xD4);
    set(h, 0x1C9, 0xD5);  // the cursor came along: entry 2 of table 3
    CHECK(h.status().stop == pica::Stop::kNone && h.lighting_table(3)[2] == 0xD5);
    free(bytes);
  }

  // The counter of changes: an entry written with what it holds is none, another value is one, a
  // loaded state is one.
  {
    pica::Gpu g;
    table(g, 4, 0x400000);
    const uint32_t after = g.lighting_changes();
    CHECK(after == pica::kLightEntries);
    table(g, 4, 0x400000);
    set(g, 0x1C5, 0x0500);
    set(g, 0x1C8, 0);  // table 5 holds 0
    CHECK(g.lighting_changes() == after);
    set(g, 0x1C8, 7);
    CHECK(g.lighting_changes() == after + 1);
    const size_t n = pica::Gpu::state_bytes();
    uint8_t* bytes = static_cast<uint8_t*>(malloc(n));
    CHECK(bytes != nullptr);
    pica::Gpu().save_state(bytes);
    CHECK(g.load_state(bytes, n));
    CHECK(g.lighting_changes() != after + 1);
    free(bytes);
  }

  // The stops: a mask other than 0xF on either, an INDEX bit past 12, a table past 23, DATA
  // before any INDEX, a DATA value with bits 24-31 set.
  {
    struct Case {
      uint32_t id, value, mask;
      const char* line;
    } cases[] = {
        {0x1C5, 0x1800, 0xF, "pica: STOP LIGHTING_LUT_INDEX (0x1C5) frame 0"},   // table 24
        {0x1C5, 0x1F00, 0xF, "pica: STOP LIGHTING_LUT_INDEX (0x1C5) frame 0"},   // table 31
        {0x1C5, 0x2000, 0xF, "pica: STOP LIGHTING_LUT_INDEX (0x1C5) frame 0"},   // bit 13
        {0x1C5, 0x0000, 0x3, "pica: STOP LIGHTING_LUT_INDEX (0x1C5) frame 0"},   // mask
        {0x1C8, 0x01000000, 0xF, "pica: STOP LIGHTING_LUT_DATA0 (0x1C8) frame 0"},
        {0x1CD, 0x0, 0x7, "pica: STOP LIGHTING_LUT_DATA5 (0x1CD) frame 0"},
    };
    for (const Case& k : cases) {
      pica::Gpu g;
      set(g, 0x1C5, 0x1700);  // table 23, the last one: fine
      CHECK(g.status().stop == pica::Stop::kNone);
      set(g, k.id, k.value, k.mask);
      CHECK(line_is(g.status(), k.line));
    }
    pica::Gpu g;
    set(g, 0x1CF, 0);
    CHECK(line_is(g.status(), "pica: STOP LIGHTING_LUT_DATA7 (0x1CF) frame 0"));
  }

  // load_state refuses a cursor past the tables.
  {
    pica::Gpu g;
    const size_t n = pica::Gpu::state_bytes();
    uint8_t* bytes = static_cast<uint8_t*>(malloc(n));
    CHECK(bytes != nullptr);
    g.save_state(bytes);
    pica::Gpu h;
    CHECK(h.load_state(bytes, n));  // no INDEX yet: the cursor at its end is valid
    // Find the cursor: the one word that changes when INDEX is written to table 23, entry 255.
    set(g, 0x1C5, 0x17FF);
    uint8_t* after = static_cast<uint8_t*>(malloc(n));
    CHECK(after != nullptr);
    g.save_state(after);
    size_t at = n;
    for (size_t i = 0; i + 4 <= n; i += 4)
      if (memcmp(bytes + i, after + i, 4) != 0) at = i;
    CHECK(at < n);
    const uint32_t past = pica::kLightTables * pica::kLightEntries + 1;
    memcpy(after + at, &past, 4);
    CHECK(!h.load_state(after, n));
    free(bytes);
    free(after);
  }
  return pass("light_lut");
}
