// The stick clicks (L3, R3) and their chords: L3 alone is the mark key, R3 alone the counter's
// key, L3+R3 together saves the current moment into a savestate, SELECT+L3+R3 loads the last one.
// The clicks are not pad bits of the game; SELECT is, and while it is part of a chord that fired
// it is taken back from the game until it is released.
//
// A click alone acts at its release (it may still become a chord while held); a chord fires once,
// at the press that completes it - the second click down while the first is held - and a held
// chord does not repeat. A click released after a chord fired is not a mark or a counter press.
// A new press of a click while the other is still held is a new edge and fires again. SELECT
// must be held before the chord completes for a load; pressed after it, it is the game's again.
// Pure and single-threaded (the UI thread's), so the host test checks it event by event
// (tests/app/t_chord.cpp).
#pragma once

#include <stdint.h>

enum class ChordAction { kNone, kMark, kCounter, kSave, kLoad };

struct Chord {
  bool down[2] = {false, false};  // L3, R3
  bool fired = false;             // a chord fired since both clicks were last up
  bool select_taken = false;      // SELECT was part of a fired load: kept from the game

  // Click `which` (0 L3, 1 R3) pressed or released, SELECT held or not at that moment. A repeat
  // press of a held click (key repeat) changes nothing.
  ChordAction click(int which, bool pressed, bool select_held) {
    if (which != 0 && which != 1) return ChordAction::kNone;
    if (pressed) {
      if (down[which]) return ChordAction::kNone;
      down[which] = true;
      if (!down[1 - which]) return ChordAction::kNone;
      fired = true;
      if (select_held) {
        select_taken = true;
        return ChordAction::kLoad;
      }
      return ChordAction::kSave;
    }
    if (!down[which]) return ChordAction::kNone;
    down[which] = false;
    ChordAction a = ChordAction::kNone;
    if (!fired) a = which == 0 ? ChordAction::kMark : ChordAction::kCounter;
    if (!down[0] && !down[1]) fired = false;
    return a;
  }

  // The window lost the focus: both clicks count as up, with no action - a click held while the
  // app was away would otherwise turn the next press of the other one into a save, and its late
  // release (if any) into a mark or a counter press. SELECT's hold is left to pad(), which the
  // caller feeds the released pad.
  void release() {
    down[0] = down[1] = false;
    fired = false;
  }

  // The pad as the game sees it: SELECT left out while a load's chord holds it; its release ends
  // that (a later press is the game's).
  uint32_t pad(uint32_t bits, uint32_t select_bit) {
    if ((bits & select_bit) == 0) select_taken = false;
    return select_taken ? bits & ~select_bit : bits;
  }
};
