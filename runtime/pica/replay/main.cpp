// pica-replay: the host tool for runtime/pica's GL path. 64-bit, headless.
//
//   pica-replay clear <out.png> <width> <height> <RRGGBBAA> <RRGGBBAA>
//       opens the headless GLES 3.2 context, clears an image to the first colour and its top row
//       to the second, and writes it as a PNG: the smoke test of the GL path. Prints
//       "pica-replay: GL_RENDERER <name>" and "pica-replay: wrote <out.png> <w>x<h>".
//   pica-replay compare <a.png> <b.png> <tolerance>
//       compares two PNGs of our own kind (png.h) pixel by pixel: a channel may differ by at
//       most <tolerance>. Prints "pica-replay: SAME max difference <d> (tolerance <t>)", or
//       "pica-replay: DIFFER ..." naming the size, or the first pixel and channel past the
//       tolerance and then a line "DIFFER pixels <n> max difference <d>" over the whole image
//       (exit 1).
//   replay, frames and digest are not implemented yet and stop by name with exit 3.
//
// Exit 0 done, 1 the images differ, 2 a usage error or a named failure ("pica-replay: FAIL ..."),
// 3 a stop.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "egl.h"
#include "png.h"

namespace {

int usage() {
  fprintf(stderr,
          "usage: pica-replay clear <out.png> <width> <height> <RRGGBBAA> <RRGGBBAA>\n"
          "       pica-replay compare <a.png> <b.png> <tolerance>\n");
  return 2;
}

int fail(const char* what, const char* why) {
  printf("pica-replay: FAIL %s: %s\n", what, why);
  return 2;
}

int stop(const char* subcommand) {
  printf("pica-replay: STOP %s is not implemented\n", subcommand);
  return 3;
}

// A decimal number in [lo, hi], or false.
bool number(const char* s, unsigned long lo, unsigned long hi, uint32_t* out) {
  char* end = nullptr;
  const unsigned long v = strtoul(s, &end, 10);
  if (s[0] < '0' || s[0] > '9' || *end != '\0' || v < lo || v > hi) return false;
  *out = uint32_t(v);
  return true;
}

// Eight hex digits RRGGBBAA, or false.
bool colour(const char* s, uint8_t rgba[4]) {
  if (strlen(s) != 8 || strspn(s, "0123456789abcdefABCDEF") != 8) return false;
  const unsigned long v = strtoul(s, nullptr, 16);
  for (int i = 0; i < 4; ++i) rgba[i] = uint8_t(v >> (24 - 8 * i));
  return true;
}

int clear(char** argv) {
  uint32_t w, h;
  uint8_t rgba[4], top[4];
  if (!number(argv[3], 1, 4096, &w) || !number(argv[4], 1, 4096, &h) || !colour(argv[5], rgba) ||
      !colour(argv[6], top))
    return usage();
  const char* why;
  if (!headless::open(&why)) return fail("EGL", why);
  printf("pica-replay: GL_RENDERER %s\n", headless::renderer());
  png::Image image;
  image.width = w, image.height = h;
  image.rgba = static_cast<uint8_t*>(malloc(size_t(w) * h * 4));
  if (image.rgba == nullptr) return fail("clear", "out of memory");
  const bool ok = headless::clear(w, h, rgba, top, image.rgba, &why) && png::write(argv[2], image, &why);
  png::release(&image);
  if (!ok) return fail(argv[2], why);
  printf("pica-replay: wrote %s %ux%u\n", argv[2], w, h);
  return 0;
}

int compare(char** argv) {
  uint32_t tolerance;
  if (!number(argv[4], 0, 255, &tolerance)) return usage();
  png::Image a, b;
  const char* why;
  if (!png::read(argv[2], &a, &why)) return fail(argv[2], why);
  if (!png::read(argv[3], &b, &why)) {
    png::release(&a);
    return fail(argv[3], why);
  }
  int code = 0;
  uint32_t max = 0;
  size_t over = 0;  // pixels with a channel past the tolerance
  if (a.width != b.width || a.height != b.height) {
    printf("pica-replay: DIFFER size %ux%u vs %ux%u\n", a.width, a.height, b.width, b.height);
    code = 1;
  }
  for (size_t p = 0; code == 0 && p < size_t(a.width) * a.height; ++p) {
    bool past = false;
    for (size_t c = 0; c < 4; ++c) {
      const size_t i = p * 4 + c;
      const uint32_t d = a.rgba[i] > b.rgba[i] ? a.rgba[i] - b.rgba[i] : b.rgba[i] - a.rgba[i];
      if (d > max) max = d;
      if (d > tolerance && !past) {
        past = true;
        if (over == 0)
          printf("pica-replay: DIFFER at x=%zu y=%zu %c %u vs %u (tolerance %u)\n", p % a.width,
                 p / a.width, "RGBA"[c], a.rgba[i], b.rgba[i], tolerance);
      }
    }
    if (past) ++over;
  }
  if (over > 0) {
    // The whole image is scanned, so a caller can tell one stray pixel from a different picture.
    printf("pica-replay: DIFFER pixels %zu max difference %u (tolerance %u)\n", over, max, tolerance);
    code = 1;
  }
  if (code == 0) printf("pica-replay: SAME max difference %u (tolerance %u)\n", max, tolerance);
  png::release(&a);
  png::release(&b);
  return code;
}

int command(int argc, char** argv) {
  if (argc >= 2 && (strcmp(argv[1], "replay") == 0 || strcmp(argv[1], "frames") == 0 ||
                    strcmp(argv[1], "digest") == 0))
    return stop(argv[1]);
  if (argc == 7 && strcmp(argv[1], "clear") == 0) return clear(argv);
  if (argc == 5 && strcmp(argv[1], "compare") == 0) return compare(argv);
  return usage();
}

}  // namespace

int main(int argc, char** argv) { return command(argc, argv); }
