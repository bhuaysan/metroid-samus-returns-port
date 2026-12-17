// The title table (runtime/guest/title.h) on this host: the Samus Returns row by hash and by
// option, its region and languages, its Thumb range, and that nothing else has a row.
#include <stdio.h>
#include <string.h>

#include "../../runtime/guest/title.h"

static int failed = 0;
#define CHECK(c) \
  do { if (!(c)) { printf("FAIL title_table:%d %s\n", __LINE__, #c); failed = 1; } } while (0)

int main() {
  const Title* t = title_by_option("eur");
  CHECK(t != nullptr);
  if (t == nullptr) return 1;
  CHECK(title_by_hash(t->image_hash) == t);
  CHECK(t->image_hash != 0);
  CHECK(strcmp(t->name, "Samus Returns EUR") == 0);
  CHECK(t->program_id == 0x00040000001BFB00ull && strcmp(t->product_code, "CTR-P-A9AP") == 0);

  // An image or an option without a row gets none, a near miss included.
  CHECK(title_by_hash(0) == nullptr && title_by_hash(t->image_hash ^ 1) == nullptr);
  CHECK(title_by_option("usa") == nullptr && title_by_option("") == nullptr);

  // EUR, and the six languages with a text file of their own; the rest is English, as in the game.
  CHECK(t->cfg_region == 2);
  const struct { const char* code; uint8_t value; } kWant[] = {
      {"en", 1}, {"fr", 2}, {"de", 3}, {"it", 4}, {"es", 5}, {"nl", 8},
      {"pt", 1}, {"ru", 1}, {"ja", 1}, {"e", 1}, {"", 1}, {nullptr, 1}};
  for (const auto& w : kWant) {
    if (title_language(*t, w.code) == w.value) continue;
    printf("FAIL title_table: language %s gives %u\n", w.code ? w.code : "(none)",
           unsigned(title_language(*t, w.code)));
    failed = 1;
  }
  // A row without languages is asked for none of its own; one without English has no better answer.
  CHECK(title_language(Title{}, "en") == 0);
  CHECK(title_language_ok("nl") && title_language_ok("abcdefgh"));
  CHECK(!title_language_ok("n") && !title_language_ok("NL") && !title_language_ok("abcdefghi") &&
        !title_language_ok("e1"));

  // One range, the block without A32 code the patcher looks for. The mixed block at 0x002FCEE8 holds A32
  // service calls: a range that covers one of them leaves it unpatched, and the game dies.
  CHECK(t->thumb_range_count == 1 && t->thumb_ranges != nullptr);
  if (t->thumb_range_count == 1)
    CHECK(t->thumb_ranges[0].first == 0x00100048u && t->thumb_ranges[0].last == 0x00108D49u);

  if (!failed) printf("PASS title_table\n");
  return failed;
}
