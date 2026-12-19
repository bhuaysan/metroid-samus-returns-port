// Plain text on a panel: a game started by the platform's menu can show a message (a refused
// dump, an install's result, a question) on the panels, since the menu shows no message from the
// game it starts. The glyphs are our own 5x7 bitmap font with descenders, defined here: no font
// file and no font library. Pure: it draws into memory; the caller puts that on the panels.
#ifndef APP_LINUX_TEXT_H
#define APP_LINUX_TEXT_H

#include <stddef.h>
#include <stdint.h>

namespace text {

// A glyph is kGlyphW x kGlyphH pixels - a 5x7 letter and two rows for descenders - in a cell of
// kCellW x kCellH (a column and three rows of space), each drawn as a scale x scale square.
constexpr int kGlyphW = 5, kGlyphH = 9, kCellW = 6, kCellH = 12;
constexpr int kMaxCols = 160, kMaxLines = 64;

// The kGlyphH rows of the glyph of byte c, bit 4 the leftmost column: printable ASCII
// (0x20..0x7e) has its own; any other byte draws as '?'.
const uint8_t* glyph(unsigned char c);

// The text as one byte per character: a UTF-8 sequence (or any byte >= 0x80) becomes one '?', a
// tab a space, '\n' stays, other control bytes go. At most out_size - 1 bytes, NUL-terminated.
size_t normalise(const char* in, char* out, size_t out_size);

// Splits `text` (normalised) into lines of at most `cols` characters (1..kMaxCols): at each '\n'
// and, within a paragraph, at the last space that fits; a word longer than a line is cut. The
// spaces at a wrap go. At most kMaxLines lines; returns the count (0 for an empty text).
int wrap(const char* text, int cols, char out[kMaxLines][kMaxCols + 1]);

// A 32-bit pixel buffer (XRGB8888 in memory order B, G, R, X: DRM_FORMAT_XRGB8888 little-endian).
struct Canvas {
  uint32_t* px;
  int width, height;
  int stride;  // pixels from one row to the next
};

// Clears the canvas to `bg` and draws `text` (any bytes; normalised here) in `fg`: glyphs at
// `scale`, wrapped to the width less `margin` on each side, from `margin` down. Lines past the
// bottom are left out and the last line drawn ends in "..." then. Returns the lines drawn.
int draw(const Canvas& c, const char* text, int scale, int margin, uint32_t fg, uint32_t bg);

}  // namespace text

#endif  // APP_LINUX_TEXT_H
