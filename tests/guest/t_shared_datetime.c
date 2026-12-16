#include "guest_test.h"

// The shared page's DATETIME_0 (0x1FF81020) is filled: milliseconds since 1900-01-01
// (2026-01-01), the tick it was written at (0, the virtual clock's start), the rate word
// 0x0FFB0FF0, three zero words; the selector at 0x1FF81000 picks slot 0.
void test_main(void) {
  const volatile uint32_t* sel = (const volatile uint32_t*)0x1FF81000u;
  const volatile uint32_t* dt = (const volatile uint32_t*)0x1FF81020u;
  CHECK((*sel & 1u) == 0);
  const uint64_t ms = ((uint64_t)dt[1] << 32) | dt[0];
  CHECK(ms == 46021ull * 86400000ull);               // 1900-01-01 + 46,021 days = 2026-01-01
  CHECK(dt[2] == 0 && dt[3] == 0);                   // tick at update
  CHECK(dt[4] == 0x0FFB0FF0u);
  CHECK(dt[5] == 0 && dt[6] == 0 && dt[7] == 0);
  PASS("shared_datetime");
}
