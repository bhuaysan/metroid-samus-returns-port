// The table of runtime/guest/title.h. It is empty until a title row is added by its own ticket.
#include "title.h"

#include <string.h>

namespace {

constexpr Title kTitles[1] = {};
constexpr unsigned kTitleCount = 0;

}  // namespace

const Title* title_by_hash(uint64_t hash) {
  for (unsigned i = 0; i < kTitleCount; ++i)
    if (kTitles[i].image_hash == hash) return &kTitles[i];
  return nullptr;
}

const Title* title_by_option(const char* option) {
  for (unsigned i = 0; i < kTitleCount; ++i)
    if (strcmp(kTitles[i].option, option) == 0) return &kTitles[i];
  return nullptr;
}

uint8_t title_language(const Title& title, const char* code) {
  for (unsigned i = 0; i < 5; ++i) {
    const TitleLanguage& l = title.languages[i];
    if (l.code[0] == '\0') continue;
    if (code != nullptr && strcmp(l.code, code) == 0) return l.value;
  }
  for (unsigned i = 0; i < 5; ++i) {
    const TitleLanguage& l = title.languages[i];
    if (l.code[0] != '\0' && strcmp(l.code, "en") == 0) return l.value;
  }
  return 0;
}

bool title_language_ok(const char* code) {
  size_t n = 0;
  for (; code[n] != '\0'; ++n)
    if (code[n] < 'a' || code[n] > 'z' || n == 8) return false;
  return n >= 2;
}
