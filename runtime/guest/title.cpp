// The table of runtime/guest/title.h.
// The image hash is state_image_hash() of the decoded code.elf before apply_patches; the guest
// prints it for an image without a row ("guest: title none: ...").
#include "title.h"

#include <string.h>

namespace {

// docs/titles/msr.md section 7: the block of Thumb functions without any A32 word the patcher looks
// for, up to the last byte of its last function. The other block named there is mixed: it holds A32
// service calls and thread-register reads, so it must be patched and is not listed.
constexpr ThumbRange kMsrThumb[] = {{0x00100048u, 0x00108D49u}};

constexpr Title kTitles[] = {
    // Languages (values: https://www.3dbrew.org/wiki/Config_Savegame, "Languages"; which ones the
    // game has: docs/titles/msr.md section 9).
    {"Samus Returns EUR", "eur", 0xE8881AF3459AA679ull, 0x00040000001BFB00ull, "CTR-P-A9AP", 2,
     {{"en", 1}, {"fr", 2}, {"de", 3}, {"it", 4}, {"es", 5}, {"nl", 8}},
     kMsrThumb, sizeof kMsrThumb / sizeof kMsrThumb[0]},
};
constexpr unsigned kTitleCount = sizeof kTitles / sizeof kTitles[0];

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
  for (unsigned i = 0; i < kTitleLanguages; ++i) {
    const TitleLanguage& l = title.languages[i];
    if (l.code[0] == '\0') continue;
    if (code != nullptr && strcmp(l.code, code) == 0) return l.value;
  }
  for (unsigned i = 0; i < kTitleLanguages; ++i) {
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
