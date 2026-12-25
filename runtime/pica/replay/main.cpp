// pica-replay: the host tool for runtime/pica's GL path. 64-bit, headless.
//
//   pica-replay replay <capture-dir> [<frame> <top.png> <bottom.png>]
//       replays a capture recording through runtime/pica; its last line is "pica: END after <n>
//       frames" (exit 0) or the "pica: STOP ..." line of the first thing without an
//       implementation (exit 3) - replay.h. With a frame and two paths it also writes the two
//       screens' images at the end of that frame (replay.h, Shot).
//   pica-replay clear <out.png> <width> <height> <RRGGBBAA> <RRGGBBAA>
//       opens the headless GLES 3.2 context, clears an image to the first colour and its top row
//       to the second, and writes it as a PNG: the smoke test of the GL path. Prints
//       "pica-replay: GL_RENDERER <name>" and "pica-replay: wrote <out.png> <w>x<h>".
//   pica-replay frames <capture-dir> <from> <to> [digest]
//       replays the recording as the app does (replay.h, Session) and times frames from..to with
//       the replay's stage profile (profile.h): "pica-replay: frames <from>-<to>: ms parse ..
//       draw .. (<n> draws: arrays .. config .. gl .. rest ..) ...; us per draw <x>", and the
//       CLOCK_MONOTONIC ns at the first and after the last timed frame ("monotonic <a> <b>", for
//       `perf report --time` of a `perf record -k CLOCK_MONOTONIC`). With `digest`, each frame
//       from..to whose two screens are loaded prints "frame <k> top <crc32> bottom <crc32>": the
//       crc32 of each screen's RGBA pixels as replay's PNG of that frame holds them (screen_shown;
//       each a read-back, so time runs without `digest`), so two builds' pictures are compared at
//       every frame. Without `digest` each frame whose screens may have changed takes both
//       screens' textures as the app's present does (session_screen_texture). Then
//       "pica-replay: frames <from>-<to>: stages, ms (entered): ..." (every stage of profile.h,
//       and the pictures counted), "... read-backs: ...", "... cpu transfers: ..." and "...
//       screen loads: ..." and "... copies in GL: ..." (profile.h, format_tally), "... copies in GL
//       per picture: <n>". Then "pica-replay: frames <from>-<to>: loads ..." (profile.h, format_loads):
//       the render-target loads by cause with their colour and depth bytes, "pica-replay: frames
//       <from>-<to>: overlaps ..." (profile.h, format_overlaps): the overlap drops by kind and
//       the most frequent pairs, and "pica-replay: frames <from>-<to>: draws ..." (profile.h,
//       format_changes): per draw what changed since the draw before. Its last line is the
//       replay's (END, STOP).
//   pica-replay digest <capture-dir> [--save <frame> <renderer.bin>] [--load <renderer.bin>]
//       the renderer's part of a savestate: replays the recording as the app does and prints
//       "frame <k> top <crc32> bottom <crc32>" (as `frames ... digest`) for every frame whose two
//       screens are loaded. --save writes the session's state before frame <frame> ("pica-replay:
//       state saved before frame <frame> to <file>"; after the last frame when <frame> is the one
//       after it); --load starts from such a state, and the recording must then start at its
//       frame (one made by a guest loaded from the same savestate). Its last line is "pica: END
//       after <n> frames", n the frame after the last, or the STOP line. With
//       PICA_REPLAY_DIGEST_SHOWN=1 each frame's line goes on with " shown <w>x<h> <crc32> <w>x<h>
//       <crc32>": the two screens' GL textures as the app presents them (with PICA_REPLAY_NATIVE
//       at that size), read before the memory's digest.
//   Env: PICA_REPLAY_DIRECT=1 each draw's GL calls made at once (pipeline.h kLeverDirect; the
//   default lists them); PICA_REPLAY_SINGLE=1 one held draw at a time (pipeline.h kLeverSingle;
//   the default holds several); PICA_REPLAY_DEFER_LOG=1 a line "pica-replay: deferred ..." on
//   stderr at the end (the lists made); PICA_REPLAY_SEPARABLE=1 each draw's shaders as two
//   separable programs in a pipeline object (pipeline.h kLeverSeparable; the default is one linked
//   program each); PICA_REPLAY_LINK_LOG=1 a line "pica-replay: link ..." on stderr per program
//   linked from source; PICA_REPLAY_PAIR_LOG=<file> one line appended to <file> per linked pair the
//   recording draws with, "pair <glsl-fnv of the vertex shader> instances <n> fragment
//   <glsl-fnv> in <capture-dir>" (n 0: the vertex program itself, else its variant), so many
//   replays can share one file; PICA_REPLAY_BINARY_DIR=<dir> the program-binary cache in <dir>
//   (fshader.h set_binary_dir, as the app's shader-cache), and PICA_REPLAY_PAIRS=<ms> (with the
//   directory) the pairs linked off the render thread as the app links them (pairlink.h), <ms>
//   waited before each (0: none), a line "pica-replay: pairs ..." on stderr at the end;
//   PICA_REPLAY_NATIVE=1 the screens rendered at the panels' size (targets.h): replay's PNGs are
//   then 640x384 and 640x480, the GL textures as presented; PICA_REPLAY_NATIVE=2 each screen at
//   twice its size (800x480, 640x480); `frames ... digest` stays on memory (1x).
//   pica-replay compare <a.png> <b.png> <tolerance>
//       compares two PNGs of our own kind (png.h) pixel by pixel: a channel may differ by at
//       most <tolerance>. Prints "pica-replay: SAME max difference <d> (tolerance <t>)", or
//       "pica-replay: DIFFER ..." naming the size, or the first pixel and channel past the
//       tolerance and then a line "DIFFER pixels <n> max difference <d>" over the whole image
//       (exit 1).
//
// Exit 0 done, 1 the images differ, 2 a usage error or a named failure ("pica-replay: FAIL ..."),
// 3 a replay stopped.
#include <GLES3/gl32.h>
#include <EGL/egl.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "egl.h"
#include "fshader.h"
#include "once_run.h"
#include "pairlink.h"
#include "pipeline.h"
#include "png.h"
#include "profile.h"
#include "record_ahead.h"
#include "replay.h"
#include "targets.h"

namespace {

int usage() {
  fprintf(stderr,
          "usage: pica-replay replay <capture-dir> [<frame> <top.png> <bottom.png>]\n"
          "       pica-replay clear <out.png> <width> <height> <RRGGBBAA> <RRGGBBAA>\n"
          "       pica-replay frames <capture-dir> <from> <to> [digest]\n"
          "       pica-replay digest <capture-dir> [--save <frame> <renderer.bin>] [--load <renderer.bin>]\n"
          "       pica-replay compare <a.png> <b.png> <tolerance>\n");
  return 2;
}

int fail(const char* what, const char* why) {
  printf("pica-replay: FAIL %s: %s\n", what, why);
  return 2;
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

void plan_ahead(Session* session, RecordAhead* ahead, FILE* data, FILE* index,
                const uint8_t* frame, uint32_t size, uint32_t k) {
  ahead->before(data, index, frame, size, k, [&](const uint8_t* r, uint32_t n, uint32_t j) {
    session_plan_ahead(session, r, n, j);
  });
}

// pica-replay frames: the recording through a Session, frames from..to timed.
int frames(char** argv, int argc) {
  uint32_t from, to;
  if (!number(argv[3], 0, 0xFFFFFFFF, &from) || !number(argv[4], 0, 0xFFFFFFFF, &to) || to < from)
    return usage();
  const bool digest = argc == 6;
  if (digest && strcmp(argv[5], "digest") != 0) return usage();
  char path[4096];
  snprintf(path, sizeof path, "%s/capture.bin", argv[2]);
  FILE* data = fopen(path, "rb");
  snprintf(path, sizeof path, "%s/index.bin", argv[2]);
  FILE* index = fopen(path, "rb");
  if (data == nullptr || index == nullptr) {
    if (data != nullptr) fclose(data);
    if (index != nullptr) fclose(index);
    return fail(argv[2], "cannot open capture.bin and index.bin");
  }
  const char* why;
  if (!headless::open(&why)) return fail("EGL", why);
  Session* session = session_open();
  if (session == nullptr) return fail("session", "out of memory");
  if (once::plan_thread) session_plan_thread(session);
  RecordAhead ahead;
  uint8_t entry[16];
  uint8_t* frame = nullptr;
  static uint8_t shown[400 * 240 * 4];  // a screen as its PNG holds it (screen_shown)
  uint32_t k = 0;
  int code = 0;
  uint64_t t0 = 0, t1 = 0;
  uint32_t changes = 0, pictures = 0;
  once::Counts was, now;  // draw-once before frame `from` and after frame `to`
  // The records' own checks are session_frame()'s; the index is read in order (replay() checks
  // the offsets, and this mode is for recordings replay() has read).
  if (fread(entry, 1, 16, index) != 16) code = fail(argv[2], "index.bin has no header");
  for (; code == 0 && fread(entry, 1, 16, index) == 16; ++k) {
    const uint32_t size = uint32_t(entry[4] | entry[5] << 8 | entry[6] << 16) | uint32_t(entry[7]) << 24;
    uint64_t at = 0;
    for (int i = 15; i >= 8; --i) at = at << 8 | entry[i];
    uint8_t* grown = static_cast<uint8_t*>(realloc(frame, size));
    if (grown == nullptr || fseek(data, long(at), SEEK_SET) != 0 || fread(grown, 1, size, data) != size) {
      frame = grown != nullptr ? grown : frame;
      code = fail(argv[2], "cannot read a frame record");
      break;
    }
    frame = grown;
    if (k == from) profile::reset(), t0 = profile::now_ns(), was = session_once_counts(session);
    if (once::plan_thread) plan_ahead(session, &ahead, data, index, frame, size, k);
    profile::on = k >= from && k <= to;
    const int r = session_frame(session, frame, size, k, nullptr);
    if (r != 0) {
      profile::on = false;
      printf("%s\n", session_line(session));
      code = r == 3 ? 3 : 2;
      break;
    }
    // The app presents a frame whose screens may have changed, each screen from its GL texture
    // (app.cpp): so here, without the present, so that what that costs is counted too.
    if (session_screen_changes(session) != changes) {
      changes = session_screen_changes(session);
      if (profile::on) ++pictures;
      for (int i = 0; i < 2 && !digest; ++i) {
        uint32_t rows;
        if (session_screen_loaded(session, i) &&
            session_screen_texture(session, i, &rows) == 0) {
          printf("%s\n", session_line(session));
          code = 2;
        }
      }
    }
    profile::on = false;
    if (k == to) t1 = profile::now_ns(), now = session_once_counts(session);
    if (code != 0) break;
    if (digest && k >= from && k <= to && session_screen_loaded(session, 0) &&
        session_screen_loaded(session, 1)) {
      uint32_t crc[2], rows;
      profile::on = true;  // the digest's own read-backs are counted, under their own name
      for (int i = 0; i < 2; ++i) {
        const uint8_t* p = session_screen(session, i, &rows);
        crc[i] = 0;
        if (p == nullptr) continue;
        screen_shown(p, rows, shown);
        crc[i] = png::crc32(shown, size_t(rows) * 240 * 4);
      }
      profile::on = false;
      printf("frame %u top %08X bottom %08X\n", k, crc[0], crc[1]);
    }
  }
  free(frame);
  fclose(data);
  fclose(index);
  if (code == 0) {
    using namespace profile;
    const double ms_draw = double(ns[kDraw] + ns[kDrawArrays] + ns[kDrawConfig] + ns[kDrawGl]) / 1e6;
    const uint64_t draws = count[kDraw];
    printf("pica-replay: frames %u-%u: ms parse %.1f draw %.1f (%llu draws: arrays %.1f config %.1f "
           "gl %.1f rest %.1f) flush %.1f load %.1f transfer %.1f shader %.1f (%llu) texture %.1f "
           "(%llu); us per draw %.3f; monotonic %llu %llu\n",
           from, to, double(ns[kParse]) / 1e6, ms_draw, (unsigned long long)draws,
           double(ns[kDrawArrays]) / 1e6, double(ns[kDrawConfig]) / 1e6, double(ns[kDrawGl]) / 1e6,
           double(ns[kDraw]) / 1e6, double(ns[kFlush]) / 1e6, double(ns[kLoad]) / 1e6,
           double(ns[kTransfer]) / 1e6, double(ns[kShader]) / 1e6, (unsigned long long)count[kShader],
           double(ns[kTexUpload]) / 1e6, (unsigned long long)count[kTexUpload],
           draws ? 1000.0 * ms_draw / double(draws) : 0.0, (unsigned long long)t0,
           (unsigned long long)t1);
    static const char* const kStage[] = {"parse",      "draw",          "flush",       "load",
                                         "gpu-wait",   "read-colour",   "detile-colour",
                                         "depth-pass", "detile-depth",  "transfer",    "shader",
                                         "texture",    "draw-arrays",   "draw-config", "draw-gl"};
    static_assert(sizeof kStage / sizeof kStage[0] == kStages);
    printf("pica-replay: frames %u-%u: stages, ms (entered):", from, to);
    for (int i = 0; i < kStages; ++i)
      printf(" %s %.1f (%llu)", kStage[i], double(ns[i]) / 1e6, (unsigned long long)count[i]);
    printf("; %u pictures, %llu source tiles uploaded\n", pictures,
           (unsigned long long)gl_source_tiles);
    for (int i = 0; i < kTallies; ++i) {
      char line[8192];
      format_tally(line, sizeof line, static_cast<Tally>(i));
      printf("pica-replay: frames %u-%u: %s\n", from, to, line);
    }
    printf("pica-replay: frames %u-%u: copies in GL per picture: %.2f\n", from, to,
           pictures != 0 ? double(tally(kGlCopies)) / pictures : 0.0);
    char load_line[512], overlap_line[1024], changed[1024];
    format_loads(load_line, sizeof load_line);
    printf("pica-replay: frames %u-%u: %s\n", from, to, load_line);
    printf("pica-replay: frames %u-%u: fill bytes saved: scan %llu copy %llu\n", from, to,
           (unsigned long long)fill_scan_bytes_saved, (unsigned long long)fill_copy_bytes_saved);
    format_overlaps(overlap_line, sizeof overlap_line);
    printf("pica-replay: frames %u-%u: %s\n", from, to, overlap_line);
    format_changes(changed, sizeof changed);
    printf("pica-replay: frames %u-%u: draws %s\n", from, to, changed);
    const auto n = [&](uint64_t once::Counts::* f) {
      return (unsigned long long)(k > to ? now.*f - was.*f : 0);
    };
    printf("pica-replay: frames %u-%u: once walked %llu planned %llu refused %llu draws %llu "
           "left out %llu restores %llu swaps %llu in memory %llu redirects %llu left owed %llu "
           "numbering ms %.1f waited ms %.1f differ %llu\n",
           from, to, n(&once::Counts::frames), n(&once::Counts::planned), n(&once::Counts::refused),
           n(&once::Counts::draws), n(&once::Counts::skipped), n(&once::Counts::restores),
           n(&once::Counts::swaps), n(&once::Counts::by_memory), n(&once::Counts::redirects),
           n(&once::Counts::owed),
           double(n(&once::Counts::ns)) / 1e6, double(n(&once::Counts::wait_ns)) / 1e6,
           n(&once::Counts::differ));
    if (k <= to) printf("pica-replay: FAIL the recording has %u frames\n", k), code = 2;
    else printf("pica: END after %u frames\n", k);
  }
  session_close(session);
  return code;
}

// The GL texture screen `i` is presented from (session_screen_texture): its size and the crc32
// of its texels. False when there is none or GL fails.
bool shown_digest(Session* session, int i, uint32_t* w, uint32_t* h, uint32_t* crc) {
  uint32_t rows;
  const uint32_t texture = session_screen_texture(session, i, &rows, w, h);
  if (texture == 0) return false;
  uint8_t* texels = static_cast<uint8_t*>(malloc(size_t(*w) * *h * 4));
  if (texels == nullptr) return false;
  GLuint fbo = 0;
  GLint read = 0;
  glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
  glPixelStorei(GL_PACK_ALIGNMENT, 4);
  glReadPixels(0, 0, GLsizei(*w), GLsizei(*h), GL_RGBA, GL_UNSIGNED_BYTE, texels);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, GLuint(read));
  glDeleteFramebuffers(1, &fbo);
  const bool ok = glGetError() == GL_NO_ERROR;
  *crc = png::crc32(texels, size_t(*w) * *h * 4);
  free(texels);
  return ok;
}

// pica-replay digest: the recording through a Session, each frame's screens as a digest, the
// renderer's state saved before frame `save_at` and/or the session started from one (the
// recording then starts at that state's frame).
int digest(int argc, char** argv) {
  const char* dir = argv[2];
  const char* save = nullptr;
  const char* load = nullptr;
  uint32_t save_at = 0;
  for (int i = 3; i < argc; i += 2) {
    if (strcmp(argv[i], "--load") == 0 && i + 1 < argc && load == nullptr) {
      load = argv[i + 1];
    } else if (strcmp(argv[i], "--save") == 0 && i + 2 < argc && save == nullptr &&
               number(argv[i + 1], 1, 0xFFFFFFFE, &save_at)) {
      save = argv[i + 2];
      ++i;
    } else {
      return usage();
    }
  }
  char path[4096];
  snprintf(path, sizeof path, "%s/capture.bin", dir);
  FILE* data = fopen(path, "rb");
  snprintf(path, sizeof path, "%s/index.bin", dir);
  FILE* index = fopen(path, "rb");
  if (data == nullptr || index == nullptr) {
    if (data != nullptr) fclose(data);
    if (index != nullptr) fclose(index);
    return fail(dir, "cannot open capture.bin and index.bin");
  }
  const char* why;
  if (!headless::open(&why)) return fail("EGL", why);
  uint32_t first = 0;
  Session* session = load != nullptr ? session_open_state(load, &first) : session_open();
  if (session == nullptr) return fail("session", load != nullptr ? session_line(nullptr) : "out of memory");
  if (load != nullptr) printf("pica-replay: state loaded from %s: frame %u\n", load, first);
  if (once::plan_thread) session_plan_thread(session);
  RecordAhead ahead;
  uint8_t entry[16];
  uint8_t* frame = nullptr;
  static uint8_t shown[400 * 240 * 4];
  const char* const env = getenv("PICA_REPLAY_DIGEST_SHOWN");
  const bool textures = env != nullptr && strcmp(env, "1") == 0;
  int code = 0;
  if (fread(entry, 1, 16, index) != 16) code = fail(dir, "index.bin has no header");
  for (bool any = false; code == 0 && fread(entry, 1, 16, index) == 16; any = true) {
    uint32_t k, size;
    memcpy(&k, entry, 4);
    memcpy(&size, entry + 4, 4);
    uint64_t at = 0;
    memcpy(&at, entry + 8, 8);
    // A recording made after a load starts at the state's frame.
    if (!any && k != session_next(session)) {
      printf("pica-replay: FAIL the recording starts at frame %u, the session takes frame %u\n", k,
             session_next(session));
      code = 2;
      break;
    }
    if (save != nullptr && k == save_at) {
      if (!session_save(session, save)) {
        printf("pica-replay: FAIL %s\n", session_line(session));
        code = 2;
        break;
      }
      printf("pica-replay: state saved before frame %u to %s\n", k, save);
      save = nullptr;
    }
    uint8_t* grown = static_cast<uint8_t*>(realloc(frame, size));
    if (grown == nullptr || fseek(data, long(at), SEEK_SET) != 0 || fread(grown, 1, size, data) != size) {
      frame = grown != nullptr ? grown : frame;
      code = fail(dir, "cannot read a frame record");
      break;
    }
    frame = grown;
    if (once::plan_thread) plan_ahead(session, &ahead, data, index, frame, size, k);
    const int r = session_frame(session, frame, size, k, nullptr);
    if (r != 0) {
      printf("%s\n", session_line(session));
      code = r == 3 ? 3 : 2;
      break;
    }
    if (session_screen_loaded(session, 0) && session_screen_loaded(session, 1)) {
      uint32_t crc[2], rows, gl[2][3] = {};
      // The textures first: reading a screen's bytes writes its output to memory, and its
      // texture is then one loaded from there.
      for (int i = 0; textures && code == 0 && i < 2; ++i)
        if (!shown_digest(session, i, &gl[i][0], &gl[i][1], &gl[i][2]))
          code = fail(dir, "cannot read a screen's texture");
      for (int i = 0; i < 2; ++i) {
        const uint8_t* p = session_screen(session, i, &rows);
        crc[i] = 0;
        if (p == nullptr) continue;
        screen_shown(p, rows, shown);
        crc[i] = png::crc32(shown, size_t(rows) * 240 * 4);
      }
      printf("frame %u top %08X bottom %08X", k, crc[0], crc[1]);
      if (textures)
        printf(" shown %ux%u %08X %ux%u %08X", gl[0][0], gl[0][1], gl[0][2], gl[1][0], gl[1][1],
               gl[1][2]);
      printf("\n");
    }
  }
  free(frame);
  fclose(data);
  fclose(index);
  if (code == 0 && save != nullptr) {
    // Saving after the recording's last frame: the session holds every frame of it.
    if (save_at != session_next(session)) {
      printf("pica-replay: FAIL the recording has no frame %u to save before\n", save_at);
      code = 2;
    } else if (!session_save(session, save)) {
      printf("pica-replay: FAIL %s\n", session_line(session));
      code = 2;
    } else {
      printf("pica-replay: state saved before frame %u to %s\n", save_at, save);
    }
  }
  if (code == 0) printf("pica: END after %u frames\n", session_next(session));
  session_close(session);
  return code;
}

int command(int argc, char** argv) {
  if ((argc == 5 || argc == 6) && strcmp(argv[1], "frames") == 0) return frames(argv, argc);
  if (argc >= 3 && strcmp(argv[1], "digest") == 0) return digest(argc, argv);
  if (argc == 3 && strcmp(argv[1], "replay") == 0) return replay(argv[2], nullptr);
  Shot shot = {0, {argc == 6 ? argv[4] : nullptr, argc == 6 ? argv[5] : nullptr}};
  if (argc == 6 && strcmp(argv[1], "replay") == 0)
    return number(argv[3], 0, 0xFFFFFFFF, &shot.frame) ? replay(argv[2], &shot) : usage();
  if (argc == 7 && strcmp(argv[1], "clear") == 0) return clear(argv);
  if (argc == 5 && strcmp(argv[1], "compare") == 0) return compare(argv);
  return usage();
}

}  // namespace

int main(int argc, char** argv) {
  // The direct path (pipeline.h kLeverDirect), as the app's --ei lever bit 0; the default is the
  // deferral.
  if (const char* d = getenv("PICA_REPLAY_DIRECT"); d != nullptr && strcmp(d, "1") == 0)
    pipeline::levers = pipeline::kLeverDirect;
  // The separable programs (pipeline.h kLeverSeparable). Without it, PICA_REPLAY_LINK_LOG=1
  // names each pair linked from source on stderr (fshader.h set_link_log), as the app logs it;
  // off by default, the tests read the stderr.
  const char* link_log = getenv("PICA_REPLAY_LINK_LOG");
  if (const char* l = getenv("PICA_REPLAY_SEPARABLE"); l != nullptr && strcmp(l, "1") == 0) {
    pipeline::levers |= pipeline::kLeverSeparable;
  } else if (link_log != nullptr && strcmp(link_log, "1") == 0) {
    fshader::set_link_log([](const char* stage, uint64_t hash, uint64_t key, double ms) {
      fprintf(stderr, "pica-replay: link %s %016llx key %016llx %.1f ms\n", stage,
              (unsigned long long)hash, (unsigned long long)key, ms);
    });
  }
  // The pairs drawn with (fshader.h set_pair_log), one write(2) a line on an O_APPEND file: replays
  // that run at once do not cut each other's lines.
  static int pair_log = -1;
  static const char* pair_log_of = "";
  if (const char* path = getenv("PICA_REPLAY_PAIR_LOG"); path != nullptr && *path != '\0') {
    pair_log = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (pair_log < 0) return fail(path, "cannot open the pair log");
    if (argc > 2) pair_log_of = argv[2];
    fshader::set_pair_log([](uint64_t vertex, uint32_t instances, uint64_t fragment) {
      char line[4400];
      const int n = snprintf(line, sizeof line, "pair %016llx instances %u fragment %016llx in %s\n",
                             (unsigned long long)vertex, instances, (unsigned long long)fragment,
                             pair_log_of);
      if (n <= 0 || n >= int(sizeof line) || write(pair_log, line, size_t(n)) != n) {
        fprintf(stderr, "pica-replay: FAIL the pair log: a line was not written\n");
        _exit(2);
      }
    });
  }
  // Every draw made (pipeline.h kLeverBothEyes); the default draws buffers of equal content once.
  if (const char* l = getenv("PICA_REPLAY_PLAN_CHECK"); l != nullptr && strcmp(l, "1") == 0)
    once::plan_check = true;
  if (const char* l = getenv("PICA_REPLAY_AHEAD"); l != nullptr && strcmp(l, "1") == 0)
    once::plan_thread = true;
  if (const char* l = getenv("PICA_REPLAY_BOTH"); l != nullptr && strcmp(l, "1") == 0)
    pipeline::levers |= pipeline::kLeverBothEyes;
  // One held draw at a time (pipeline.h kLeverSingle); the default holds several.
  if (const char* l = getenv("PICA_REPLAY_SINGLE"); l != nullptr && strcmp(l, "1") == 0)
    pipeline::levers |= pipeline::kLeverSingle;
  if (const char* dir = getenv("PICA_REPLAY_BINARY_DIR"); dir != nullptr && *dir != '\0')
    fshader::set_binary_dir(dir);
  // The pair thread starts with the first pair queued, on the display of the replay's context
  // (current on this thread then: Cache::get).
  static uint32_t pairs_delay = 0;
  static bool pairs_on = false, pairs_started = false;
  if (const char* d = getenv("PICA_REPLAY_PAIRS"); d != nullptr && fshader::binary_dir_set()) {
    pairs_on = true;
    pairs_delay = uint32_t(strtoul(d, nullptr, 10));
    fshader::set_pair_queue([](uint64_t key, const char* vertex, const char* fragment) {
      if (!pairs_started) {
        char why[128];
        pairs_started = true;
        if (!pairlink::start(eglGetCurrentDisplay(), pairs_delay, why, sizeof why))
          fprintf(stderr, "pica-replay: pairs: no thread: %s\n", why);
      }
      pairlink::queue(key, vertex, fragment);
    });
    pairlink::set_log([](uint64_t key, double ms, bool ok) {
      if (!ok) fprintf(stderr, "pica-replay: pairs: %016llx not linked (%.1f ms)\n",
                       (unsigned long long)key, ms);
    });
  }
  // PICA_REPLAY_NATIVE=1: the screens rendered at the panels' size (targets.h); replay's PNGs are
  // then the screens as presented, 640x384 and 640x480. PICA_REPLAY_NATIVE=2: each screen at
  // twice its size, the PNGs 800x480 and 640x480 as held in GL.
  if (const char* native = getenv("PICA_REPLAY_NATIVE"); native != nullptr) {
    targets::native_screens = strcmp(native, "1") == 0 || strcmp(native, "2") == 0;
    targets::twice_screens = strcmp(native, "2") == 0;
  }
  const int code = command(argc, argv);
  if (pairs_on) {
    pairlink::stop();
    const pairlink::Counts n = pairlink::counts();
    fprintf(stderr, "pica-replay: pairs %u queued, %u linked off the render thread (%.0f ms, max "
            "%.0f ms), %u failed, %u dropped\n", n.queued, n.linked, n.ms_sum, n.ms_max, n.failed,
            n.dropped);
  }
  return code;
}
