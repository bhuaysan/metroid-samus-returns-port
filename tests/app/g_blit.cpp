// The app's blit on the host's GLES 3.2 (app/jni/blit.h, the text app.cpp's present() compiles):
// blit::place on the RG DS's 640x480 surfaces, the RG DS Plus's 1024x768 and on others, and each
// destination pixel of the drawn image against the source pixel it must show, at 1.6x (the top
// screen, 400x240 -> 640x384), 2.0x (the bottom, 320x240 -> 640x480) and 800x480 on 1024x768, on
// an image of random pixels, so that any pixel taken from the wrong place shows. The rule tested
// is the sharp (nearest) upscale: destination pixel (dx, dy) of a w x h placement shows image pixel
// (floor((dx + 0.5) * rows / w), floor((dy + 0.5) * 240 / h)), exactly; at 2.0x that is exact
// pixel doubling, pixel (dx / 2, dy / 2), checked as such too.
// Outside the placement nothing is drawn. The texture is laid out as session_screen_texture's
// (texel (p, r) pixel p of the framebuffer's row r: image pixel (r, 239 - p)), nearest, no sampler.
// With a directory argument it also writes there, for app/screen-check.py's scaled compare
// (tests/app/check-screen.sh), host-<rows>.png (the image, rows x 240) and sharp-<rows>.png (the
// 640x480 buffer drawn). Prints "PASS blit" at the end.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <GLES3/gl32.h>

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <vector>

#include "blit.h"
#include "interpolate.h"
#include "egl.h"
#include "png.h"

namespace {

int failures = 0;
const char* g_out = nullptr;  // where the PNGs go, or none
void check(bool ok, const char* what) {
  if (ok) return;
  printf("FAIL %s\n", what);
  ++failures;
}

uint32_t g_seed = 0x14900001;
uint8_t rnd() {
  g_seed = g_seed * 1664525u + 1013904223u;
  return uint8_t(g_seed >> 24);
}

GLuint compile(GLenum kind, const char* text) {
  const GLuint s = glCreateShader(kind);
  glShaderSource(s, 1, &text, nullptr);
  glCompileShader(s);
  GLint ok = 0;
  glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[1024] = "";
    glGetShaderInfoLog(s, sizeof log, nullptr, log);
    printf("compile: %s\n", log);
  }
  check(ok == GL_TRUE, "a blit shader does not compile");
  return s;
}

// The same texture name is reused by the replay. A half-time reconstruction of a translated
// non-linear pattern must put its edges four pixels on, which a cross-fade cannot do.
void test_interpolation() {
  interpolate::History history;
  check(history.init(compile), "interpolation init");
  constexpr int w = 96, h = 144;
  GLuint image, fb, rb, vao;
  glGenVertexArrays(1, &vao);
  glBindVertexArray(vao);
  check(history.warm(vao), "midpoint warm-up");
  glGenTextures(1, &image);
  glGenRenderbuffers(1, &rb);
  glBindRenderbuffer(GL_RENDERBUFFER, rb);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, h, w);
  glGenFramebuffers(1, &fb);
  glBindFramebuffer(GL_FRAMEBUFFER, fb);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb);
  std::vector<uint8_t> pixels(w * h * 4, 255), result(pixels.size());
  auto pattern = [](int x, int y) { return 16 + (x * 53 + y * 17 + x * y) % 161; };
  auto upload = [&](int dx, int dy, bool white) {
    for (int y = 0; y < h; ++y)
      for (int x = 0; x < w; ++x)
        for (int k = 0; k < 3; ++k)
          pixels[(y * w + x) * 4 + k] = white ? 255 : pattern(x + 16 - dx, y + 16 - dy);
    glBindTexture(GL_TEXTURE_2D, image);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  };
  upload(0, 0, false);
  check(!history.pair(2, w, h), "midpoint without history");
  check(history.remember(image, 2, w, h), "first endpoint copy");
  check(history.pair(4, w, h) && !history.pair(3, w, h) && !history.pair(6, w, h) &&
        !history.pair(4, w, h + 1), "midpoint cadence or size");
  for (int mode = 0; mode < 4; ++mode) {
    const int dx = mode == 1 ? 8 : 0, dy = mode == 2 ? -8 : 0;
    upload(dx, dy, mode == 3);
    history.draw(image, fb, 0, 0, h, w);
    glReadPixels(0, 0, h, w, GL_RGBA, GL_UNSIGNED_BYTE, result.data());
    check(glGetError() == GL_NO_ERROR, "midpoint GL error");
    int bad = 0;
    for (int y = 16; y < h - 16; ++y)
      for (int x = 16; x < w - 16; ++x)
        if (abs(result[(x * h + y) * 4] - pattern(x + 16 - dx / 2, y + 16 - dy / 2)) > 2)
          ++bad;
    if (bad) printf("midpoint case %d: %d mismatches\n", mode, bad);
    check(!bad, "midpoint translation, static image or hard cut");
  }
  upload(0, 0, false);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, h * 2, w * 2);
  history.draw(image, fb, 0, 0, h * 2, w * 2);
  result.resize(pixels.size() * 4);
  glReadPixels(0, 0, h * 2, w * 2, GL_RGBA, GL_UNSIGNED_BYTE, result.data());
  int bad = 0;
  for (int y = 0; y < h * 2; ++y)
    for (int x = 0; x < w * 2; ++x)
      if (result[(x * h * 2 + y) * 4] != pattern(x / 2 + 16, y / 2 + 16)) ++bad;
  check(!bad, "interpolation softened a stationary upscale");
  glDeleteFramebuffers(1, &fb);
  glDeleteRenderbuffers(1, &rb);
  glDeleteVertexArrays(1, &vao);
  glDeleteTextures(1, &image);
}

bool same_place(const blit::Place& p, int x, int y, int w, int h) {
  return p.x == x && p.y == y && p.w == w && p.h == h;
}

void write_png(const char* name, int rows, int w, int h, const uint8_t* top_first) {
  if (g_out == nullptr) return;
  char path[1200];
  snprintf(path, sizeof path, "%s/%s-%d.png", g_out, name, rows);
  png::Image im;
  im.width = uint32_t(w), im.height = uint32_t(h);
  im.rgba = const_cast<uint8_t*>(top_first);
  const char* why = nullptr;
  if (!png::write(path, im, &why)) {
    printf("FAIL cannot write %s: %s\n", path, why);
    ++failures;
  }
}

// Draws an image of `rows` x `cols` random pixels (a screen: rows x 240 at 1x; at native
// resolution the panel's 640x384 or 640x480) at blit::place on a surface_w x surface_h colour
// buffer, reads it back and compares every pixel. Returns the pixels that differ.
int run(int rows, int cols = 240, bool fill = false, bool smooth = false,
        int surface_w = 640, int surface_h = 480) {
  std::vector<uint8_t> img(size_t(rows) * cols * 4);  // image pixel (x, y) at (y * rows + x) * 4
  for (uint8_t& b : img) b = rnd();
  for (int i = 3; i < int(img.size()); i += 4) img[size_t(i)] = 255;
  // texel (p, r) at (r * cols + p) * 4 = image (r, cols - 1 - p)
  std::vector<uint8_t> tex(img.size());
  for (int r = 0; r < rows; ++r)
    for (int p = 0; p < cols; ++p)
      memcpy(&tex[(size_t(r) * cols + size_t(p)) * 4],
             &img[(size_t(cols - 1 - p) * rows + size_t(r)) * 4], 4);
  GLuint t;
  glGenTextures(1, &t);
  glBindTexture(GL_TEXTURE_2D, t);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, cols, rows, 0, GL_RGBA, GL_UNSIGNED_BYTE, tex.data());
  // As the replay leaves its screen textures (targets.cpp): nearest.
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  GLuint rb, fb;
  glGenRenderbuffers(1, &rb);
  glBindRenderbuffer(GL_RENDERBUFFER, rb);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, surface_w, surface_h);
  glGenFramebuffers(1, &fb);
  glBindFramebuffer(GL_FRAMEBUFFER, fb);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb);
  check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "no framebuffer");

  const GLuint program = glCreateProgram();
  glAttachShader(program, compile(GL_VERTEX_SHADER, blit::kVertex));
  glAttachShader(program, compile(GL_FRAGMENT_SHADER, blit::kFragment));
  glLinkProgram(program);
  GLint linked = 0;
  glGetProgramiv(program, GL_LINK_STATUS, &linked);
  check(linked == GL_TRUE, "the blit program does not link");
  glUseProgram(program);
  glUniform1i(glGetUniformLocation(program, "image"), 0);
  glUniform2i(glGetUniformLocation(program, "size"), cols, rows);  // the texture's (app.cpp)
  GLuint vao;
  glGenVertexArrays(1, &vao);
  const blit::Place p =
      fill ? blit::fill(surface_w, surface_h) : blit::place(surface_w, surface_h, rows, cols);
  // As app.cpp's present(): reduced when larger than the place.
  const int mode = blit::filter(p, rows, cols, true, smooth);
  const bool reduce = mode != 0;  // either area filter: the check below is the same mean
  glUniform2i(glGetUniformLocation(program, "place"), p.w, p.h);
  glUniform1i(glGetUniformLocation(program, "reduce"), mode);
  glViewport(0, 0, surface_w, surface_h);
  glClearColor(1, 0, 1, 1);  // a colour no blit pixel has (alpha 255, the image's random)
  glClear(GL_COLOR_BUFFER_BIT);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, t);
  // As app.cpp: the smoothed upscale reads through a linear sampler, the sharp picture (mode 0)
  // through a nearest one; the box filter (mode 1) fetches texels and needs none.
  GLuint linear = 0;
  if (mode == 2 || mode == 0) {
    const GLint f = mode == 2 ? GL_LINEAR : GL_NEAREST;
    glGenSamplers(1, &linear);
    glSamplerParameteri(linear, GL_TEXTURE_MIN_FILTER, f);
    glSamplerParameteri(linear, GL_TEXTURE_MAG_FILTER, f);
    glSamplerParameteri(linear, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glSamplerParameteri(linear, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  }
  glBindSampler(0, linear);
  glViewport(p.x, p.y, p.w, p.h);
  glBindVertexArray(vao);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  std::vector<uint8_t> got(size_t(surface_w) * surface_h * 4);  // rows bottom first (GL)
  glReadPixels(0, 0, surface_w, surface_h, GL_RGBA, GL_UNSIGNED_BYTE, got.data());
  check(glGetError() == GL_NO_ERROR, "GL failed");

  if (g_out != nullptr && cols == 240 && !fill && !smooth) {  // the default layout's pictures only
    std::vector<uint8_t> flip(got.size());
    for (int y = 0; y < surface_h; ++y)
      memcpy(&flip[size_t(y) * surface_w * 4],
             &got[size_t(surface_h - 1 - y) * surface_w * 4], size_t(surface_w) * 4);
    write_png("sharp", rows, surface_w, surface_h, flip.data());
    write_png("host", rows, rows, 240, img.data());
  }
  const int top = surface_h - p.y - p.h;  // the image's first row, counted from the top
  int bad = 0;
  for (int dy = 0; dy < surface_h; ++dy) {
    for (int dx = 0; dx < surface_w; ++dx) {
      const uint8_t* g = &got[(size_t(surface_h - 1 - dy) * surface_w + size_t(dx)) * 4];
      uint8_t want[3] = {255, 0, 255}, alt[3] = {255, 0, 255};
      if (reduce && dx >= p.x && dx < p.x + p.w && dy >= top && dy < top + p.h) {
        // The box filter (blit.h): place pixel (ox, oy) covers image [ox, ox + 1) rx by
        // [oy, oy + 1) ry; each image pixel weighted by the area of it covered, within 1 level.
        const double rx = double(rows) / p.w, ry = double(cols) / p.h;
        const int ox = dx - p.x, oy = dy - top;
        double sum[3] = {0, 0, 0};
        for (int y = int(oy * ry); y < cols && y < (oy + 1) * ry; ++y)
          for (int x = int(ox * rx); x < rows && x < (ox + 1) * rx; ++x) {
            const double wx = std::min((ox + 1) * rx, x + 1.0) - std::max(ox * rx, double(x));
            const double wy = std::min((oy + 1) * ry, y + 1.0) - std::max(oy * ry, double(y));
            for (int c = 0; c < 3; ++c) sum[c] += wx * wy * img[(size_t(y) * rows + size_t(x)) * 4 + size_t(c)];
          }
        bool near = true;
        // The smoothed upscale's mean is GL_LINEAR's; blit.h's ASSUMPTION gives its weight 8
        // bits, so a 1/256 step of 255 levels is one more level.
        const double within = mode == 2 ? 2.0 : 1.0;
        for (int c = 0; c < 3; ++c) near &= std::abs(sum[c] / (rx * ry) - g[c]) <= within;
        if (!near) {
          if (bad < 4)
            printf("  %dx%d reduced pixel (%d, %d): got %u %u %u, want %.1f %.1f %.1f\n", rows, cols,
                   dx, dy, g[0], g[1], g[2], sum[0] / (rx * ry), sum[1] / (rx * ry), sum[2] / (rx * ry));
          ++bad;
        }
        continue;
      }
      if (dx >= p.x && dx < p.x + p.w && dy >= top && dy < top + p.h) {
        // The rule, in integers: floor((d + 0.5) * n / size) = (2d + 1) * n / (2 size).
        const int nx = (2 * (dx - p.x) + 1) * rows / (2 * p.w);
        const int ny = (2 * (dy - top) + 1) * cols / (2 * p.h);
        memcpy(want, &img[(size_t(ny) * rows + size_t(nx)) * 4], 3);
        memcpy(alt, want, 3);
        // Some placements put surface pixels' centres exactly on an edge between two image rows
        // (the native 640x384 filling 640x480 along y; the 800x480 top on 1024x768 at 480/614);
        // GL may take either neighbour (its interpolation rounds), so the row before is accepted
        // too.
        if ((2 * (dy - top) + 1) * cols % (2 * p.h) == 0 && ny > 0)
          memcpy(alt, &img[(size_t(ny - 1) * rows + size_t(nx)) * 4], 3);
        if (rows == p.w && cols == p.h && (nx != dx - p.x || ny != dy - top)) {
          check(false, "1:1: the rule is not the image's own pixel");
          return -1;
        }
        if (cols == 240 && p.w == 2 * rows && p.h == 480 &&
            (nx != (dx - p.x) / 2 || ny != (dy - top) / 2)) {
          check(false, "2.0x: the rule is not pixel doubling");
          return -1;
        }
        if (fill && cols == 240 && p.h == 2 * cols && ny != (dy - top) / 2) {
          check(false, "fill: the rule is not row doubling along the 240 axis");
          return -1;
        }
      }
      if (memcmp(g, want, 3) != 0 && memcmp(g, alt, 3) != 0) {
        if (bad < 4)
          printf("  %dx%d pixel (%d, %d): got %u %u %u, want %u %u %u\n", rows, cols, dx, dy, g[0],
                 g[1], g[2], want[0], want[1], want[2]);
        ++bad;
      }
    }
  }
  glDeleteVertexArrays(1, &vao);
  glDeleteProgram(program);
  glDeleteFramebuffers(1, &fb);
  glDeleteRenderbuffers(1, &rb);
  glDeleteTextures(1, &t);
  return bad;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc > 1) g_out = argv[1];
  // blit::place: the RG DS's two screens, then other surfaces (height or width limiting, scale 1,
  // a scale below 1, a degenerate surface).
  check(same_place(blit::place(640, 480, 400), 0, 48, 640, 384), "top on 640x480 is not 640x384 at y 48");
  check(same_place(blit::place(640, 480, 320), 0, 0, 640, 480), "bottom on 640x480 is not 640x480");
  check(same_place(blit::place(400, 240, 400), 0, 0, 400, 240), "top on 400x240 is not 1:1");
  check(same_place(blit::place(1280, 720, 400), 40, 0, 1200, 720), "top on 1280x720 is not 3x");
  check(same_place(blit::place(640, 1000, 320), 0, 260, 640, 480), "bottom on 640x1000 is not 2x");
  check(same_place(blit::place(200, 240, 400), 0, 60, 200, 120), "top on 200x240 is not 0.5x");
  check(same_place(blit::place(0, 480, 400), 0, 0, 0, 0), "a surface of width 0 gets an image");
  // Images at the panels' own size get the default layout's places at scale 1.
  check(same_place(blit::place(640, 480, 640, 384), 0, 48, 640, 384), "native top is not 1:1 at y 48");
  check(same_place(blit::place(640, 480, 640, 480), 0, 0, 640, 480), "native bottom is not 1:1");
  check(same_place(blit::place(640, 480, 400, 240), 0, 48, 640, 384), "the height's default is not 240");
  check(same_place(blit::place(640, 480, 400, 0), 0, 0, 0, 0), "an image of height 0 gets a place");
  check(same_place(blit::place(1024, 768, 800, 480), 0, 77, 1024, 614),
        "the 800x480 top on 1024x768 is not 1024x614 at y 77");
  check(same_place(blit::place(1024, 768, 640, 480), 0, 0, 1024, 768),
        "the 640x480 bottom on 1024x768 is not the whole panel");
  check(same_place(blit::fill(640, 480), 0, 0, 640, 480), "fill on 640x480 is not the whole surface");
  check(same_place(blit::fill(800, 600), 0, 0, 800, 600), "fill on 800x600 is not the whole surface");
  check(same_place(blit::fill(0, 480), 0, 0, 0, 0), "fill on a surface of width 0 gets a place");

  const char* why = nullptr;
  if (!headless::open(&why)) {
    printf("FAIL no GL context: %s\n", why);
    return 1;
  }
  test_interpolation();
  for (int w : {400, 320}) {
    const int bad = run(w);
    if (bad != 0) {
      printf("FAIL sharp %dx240 at %s: %d pixels wrong\n", w, w == 400 ? "1.6x" : "2.0x", bad);
      ++failures;
    } else {
      printf("ok sharp %dx240 at %s: every pixel of 640x480%s\n", w, w == 400 ? "1.6x" : "2.0x",
             w == 320 ? " (pixel doubling)" : "");
    }
  }
  // The RG DS Plus's 1024x768 panel: the 800x480 top at 1024x614 (blit::place rounds 614.4 down).
  // Its 480 rows put two centres exactly on an edge and the closest other centre 1/307 of a
  // texel from one.
  {
    const int bad = run(800, 480, false, false, 1024, 768);
    if (bad != 0) {
      printf("FAIL sharp 800x480 on 1024x768 at 1024x614: %d pixels wrong\n", bad);
      ++failures;
    } else {
      printf("ok sharp 800x480 on 1024x768 at 1024x614: every pixel of 1024x768\n");
    }
  }
  // The screens rendered at the panels' size, drawn 1:1, every pixel its own.
  for (int c : {384, 480}) {
    const int bad = run(640, c);
    if (bad != 0) {
      printf("FAIL native 640x%d: %d pixels wrong\n", c, bad);
      ++failures;
    } else {
      printf("ok native 640x%d at 1:1: every pixel of 640x480\n", c);
    }
  }
  // With the guest's panel lever the top fills its surface, each axis stretched on its own
  // (400x240 at x 1.6, y 2.0; the native 640x384 at y 1.25), every pixel by the same nearest rule.
  for (int c : {240, 384}) {
    const int r = c == 240 ? 400 : 640;
    const int bad = run(r, c, true);
    if (bad != 0) {
      printf("FAIL fill %dx%d: %d pixels wrong\n", r, c, bad);
      ++failures;
    } else {
      printf("ok fill %dx%d onto 640x480: every pixel%s\n", r, c, c == 240 ? " (rows doubled)" : "");
    }
  }
  // --smooth 1 (blit.h, reduce 2): an upscaled image's place pixels are the area means, at
  // 1.6 x 2.0 (the top filling the panel) and at 1.6 (letterboxed).
  check(blit::filter(blit::fill(640, 480), 400, 240, true, true) == 2 &&
            blit::filter(blit::fill(640, 480), 400, 240, true, false) == 0 &&
            blit::filter(blit::fill(640, 480), 640, 480, true, true) == 0 &&
            blit::filter(blit::place(640, 480, 800, 480), 800, 480, true, true) == 1,
        "the filter chosen is not 2 for a smoothed upscale, 0 at 1:1, 1 for the reduced 2x top");
  for (bool fill : {true, false}) {
    const int bad = run(400, 240, fill, true);
    if (bad != 0) {
      printf("FAIL smooth 400x240 %s: %d pixels wrong\n", fill ? "filling 640x480" : "at 1.6", bad);
      ++failures;
    } else {
      printf("ok smooth 400x240 %s: every pixel the area mean within 2\n", fill ? "filling 640x480" : "at 1.6");
    }
  }
  // --ei native 2: the top at twice its size, 800x480, box-filtered onto its 640x384 place
  // (blit.h, reduce); the bottom's 640x480 stays 1:1 (above). The place is the default layout's;
  // a nearest pick (reduce 0) fails the mean on random pixels.
  check(same_place(blit::place(640, 480, 800, 480), 0, 48, 640, 384), "2x top is not at the top's place");
  check(blit::reduces(blit::place(640, 480, 800, 480), 800, 480), "2x top is not reduced");
  check(!blit::reduces(blit::place(640, 480, 640, 480), 640, 480), "1:1 is reduced");
  check(!blit::reduces(blit::place(640, 480, 400), 400, 240), "an upscale is reduced");
  {
    const int bad = run(800, 480);
    if (bad != 0) {
      printf("FAIL twice 800x480 reduced to 640x384: %d pixels wrong\n", bad);
      ++failures;
    } else {
      printf("ok twice 800x480 reduced to 640x384: every pixel the box filter's mean within 1\n");
    }
  }
  // The reduce path's bound (blit.h: up to 4 image pixels per axis, r <= 3): at 2.75 a place
  // pixel starting 3/4 into an image pixel covers 4 of them along each axis (0.25 + 1 + 1 + 0.5);
  // at the 2x top's 1.25 it is never more than 2, so that case does not reach the 4th.
  check(same_place(blit::place(640, 480, 1760, 1056), 0, 48, 640, 384), "1760x1056 is not at the top's place");
  {
    const int bad = run(1760, 1056);
    if (bad != 0) {
      printf("FAIL 1760x1056 reduced to 640x384 (2.75): %d pixels wrong\n", bad);
      ++failures;
    } else {
      printf("ok 1760x1056 reduced to 640x384 (2.75): every pixel the box filter's mean within 1\n");
    }
  }
  // Both switches (--ei native 2 with the panel lever): the 2x top's 800x480 fills 640x480,
  // box-filtered along x only (r 1.25 x 1).
  {
    const int bad = run(800, 480, true);
    if (bad != 0) {
      printf("FAIL twice 800x480 filling 640x480: %d pixels wrong\n", bad);
      ++failures;
    } else {
      printf("ok twice 800x480 filling 640x480: every pixel the box filter's mean within 1\n");
    }
  }
  if (failures != 0) return 1;
  printf("PASS blit\n");
  return 0;
}
