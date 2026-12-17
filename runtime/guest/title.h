// The titles the guest runs: one row per decoded image, keyed by its hash.
// An image not in the table has no row, and nothing guesses one.
#ifndef RUNTIME_GUEST_TITLE_H
#define RUNTIME_GUEST_TITLE_H
#include <stdint.h>

constexpr unsigned kTitleLanguages = 6;   // the most languages a row can name

struct TitleLanguage {
  char code[3];      // the player's language as Android names it (ISO 639-1), e.g. "fr"
  uint8_t value;     // cfg block 0x000A0002's byte for it
};

// An inclusive address range in the executable segment that holds Thumb code.
struct ThumbRange {
  uint32_t first;
  uint32_t last;
};

struct Title {
  const char* name;           // in messages, e.g. "EUR"
  const char* option;         // --title's name for the row
  uint64_t image_hash;        // hash of the decoded image before apply_patches
  // Documentation and the import's check only; the guest never sees them (code.elf has neither).
  uint64_t program_id;        // exheader +0x200 (NCCH +0x118)
  const char* product_code;   // NCCH +0x150
  // The cfg region: 0 JPN, 1 USA, 2 EUR
  // (https://www.3dbrew.org/wiki/Nandrw/sys/SecureInfo_A, "SecureInfo Region Values").
  uint8_t cfg_region;
  // The language block's byte for each language the game offers; unused entries have an
  // empty code. The default is English when offered, otherwise 0.
  TitleLanguage languages[kTitleLanguages];
  // Ranges of the executable segment that hold Thumb code: the patcher rewrites no word
  // overlapping one of them. Empty by default: without a title row nothing is skipped.
  const ThumbRange* thumb_ranges = nullptr;
  uint8_t thumb_range_count = 0;
};

// The row whose image_hash is `hash`, or nullptr.
const Title* title_by_hash(uint64_t hash);
// The row whose option is `option`, or nullptr.
const Title* title_by_option(const char* option);
// The language block's byte for Android's language `code` (nullptr: none given) in `title`.
uint8_t title_language(const Title& title, const char* code);
// Whether `code` looks like a language as Android's Locale.getLanguage() gives it: 2 to 8
// letters a-z (ISO 639).
bool title_language_ok(const char* code);

#endif  // RUNTIME_GUEST_TITLE_H
