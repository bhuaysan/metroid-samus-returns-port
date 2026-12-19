// The stick clicks and their chords (app/jni/chord.h), event by event: L3 alone a mark and R3
// alone the counter at their release, L3+R3 a save and SELECT+L3+R3 a load at the press that
// completes the chord, once while held, and SELECT kept from the game while a load's chord holds
// it; a focus loss releases both clicks with no action. Prints "PASS chord" or each failure.
#include <stdio.h>

#include "chord.h"

namespace {
int failures = 0;
constexpr uint32_t kSelect = 1u << 2;

void expect(bool ok, int line, const char* what) {
  if (ok) return;
  printf("FAIL line %d: %s\n", line, what);
  ++failures;
}
#define EXPECT(c) expect((c), __LINE__, #c)
using A = ChordAction;
}  // namespace

int main() {
  {  // L3 alone: a mark at its release, nothing at its press
    Chord c;
    EXPECT(c.click(0, true, false) == A::kNone);
    EXPECT(c.click(0, false, false) == A::kMark);
  }
  {  // R3 alone: the counter at its release
    Chord c;
    EXPECT(c.click(1, true, false) == A::kNone);
    EXPECT(c.click(1, false, false) == A::kCounter);
  }
  {  // L3 then R3: a save at R3's press, nothing more while held or at the releases
    Chord c;
    EXPECT(c.click(0, true, false) == A::kNone);
    EXPECT(c.click(1, true, false) == A::kSave);
    EXPECT(c.click(1, true, false) == A::kNone);  // a key repeat of a held click
    EXPECT(c.click(0, true, false) == A::kNone);
    EXPECT(c.click(1, false, false) == A::kNone);
    EXPECT(c.click(0, false, false) == A::kNone);
    // Both up: the next L3 alone is a mark again, the next chord a save again.
    EXPECT(c.click(0, true, false) == A::kNone);
    EXPECT(c.click(0, false, false) == A::kMark);
    EXPECT(c.click(1, true, false) == A::kNone);
    EXPECT(c.click(0, true, false) == A::kSave);
    EXPECT(c.click(0, false, false) == A::kNone);
    EXPECT(c.click(1, false, false) == A::kNone);
  }
  {  // R3 pressed again while L3 is held after a chord: a new edge, a new save; no mark after
    Chord c;
    c.click(0, true, false);
    EXPECT(c.click(1, true, false) == A::kSave);
    EXPECT(c.click(1, false, false) == A::kNone);
    EXPECT(c.click(1, true, false) == A::kSave);
    EXPECT(c.click(0, false, false) == A::kNone);
    EXPECT(c.click(1, false, false) == A::kNone);
  }
  {  // SELECT held before the chord completes: a load, and SELECT kept from the game until released
    Chord c;
    EXPECT(c.pad(kSelect | 1, kSelect) == (kSelect | 1));  // SELECT (and A) reach the game
    EXPECT(c.click(0, true, true) == A::kNone);
    EXPECT(c.click(1, true, true) == A::kLoad);
    EXPECT(c.pad(kSelect | 1, kSelect) == 1);  // SELECT taken, A not
    EXPECT(c.click(1, false, true) == A::kNone);
    EXPECT(c.click(0, false, true) == A::kNone);
    EXPECT(c.pad(kSelect, kSelect) == 0);  // still held: still taken
    EXPECT(c.pad(0, kSelect) == 0);        // released
    EXPECT(c.pad(kSelect, kSelect) == kSelect);  // a new press is the game's
  }
  {  // SELECT pressed only after the chord fired: a save, and SELECT stays the game's
    Chord c;
    c.click(0, true, false);
    EXPECT(c.click(1, true, false) == A::kSave);
    EXPECT(c.pad(kSelect, kSelect) == kSelect);
  }
  {  // L3 held, then SELECT, then R3: a load (SELECT held when the chord completes)
    Chord c;
    EXPECT(c.click(0, true, false) == A::kNone);
    EXPECT(c.click(1, true, true) == A::kLoad);
  }
  {  // a release of a click that is not down, and a click that is not L3 or R3: nothing
    Chord c;
    EXPECT(c.click(0, false, false) == A::kNone);
    EXPECT(c.click(2, true, false) == A::kNone);
    EXPECT(c.click(-1, true, false) == A::kNone);
    EXPECT(c.pad(kSelect, kSelect) == kSelect);
  }
  {  // L3 held when the focus goes; back, R3 alone is the counter, no save; a late release of L3
     // is nothing
    Chord c;
    EXPECT(c.click(0, true, false) == A::kNone);
    c.release();
    EXPECT(c.click(1, true, false) == A::kNone);
    EXPECT(c.click(1, false, false) == A::kCounter);
    EXPECT(c.click(0, false, false) == A::kNone);
  }
  {  // a chord that fired, both held when the focus goes; back, L3 alone is a mark
    Chord c;
    c.click(0, true, false);
    EXPECT(c.click(1, true, false) == A::kSave);
    c.release();
    EXPECT(c.click(0, true, false) == A::kNone);
    EXPECT(c.click(0, false, false) == A::kMark);
  }
  {  // a load's SELECT held when the focus goes: the released pad (0) ends its hold
    Chord c;
    c.click(0, true, true);
    EXPECT(c.click(1, true, true) == A::kLoad);
    c.release();
    EXPECT(c.pad(0, kSelect) == 0);
    EXPECT(c.pad(kSelect, kSelect) == kSelect);
  }
  if (failures != 0) return 1;
  printf("PASS chord\n");
  return 0;
}
