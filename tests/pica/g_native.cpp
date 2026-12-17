// Render targets at a scale over their memory size (runtime/pica/replay/targets.h, Scale and
// native_screens): the viewport's rounding per axis; off, the GL size is the memory size; on, the
// screens' pairs at the panels' sizes, guest memory keeping the 1x bytes (the load up nearest, the
// reduction to 1x on the GPU), and the DisplayTransfer in GL at the source's scale.
#include <GLES3/gl32.h>

#include "egl.h"
#include "pica_test.h"
#include "targets.h"
#include "transfer.h"

namespace {

uint8_t vram[pica::kVramBytes];
constexpr uint32_t kScreens[2] = {400, 320};  // the screens' rows (240 pixels each)

void put(pica::Gpu& g, uint32_t id, uint32_t value, uint32_t mask = 0xF) {
  const uint32_t w[] = {value, hdr(id, mask, 0, false)};
  g.submit(w, 2);
}

// A w x h RGBA8 colour buffer and a D24S8 depth buffer, both written by draws.
void setup_at(pica::Gpu& g, uint32_t w, uint32_t h, uint32_t colour, uint32_t depth) {
  const uint32_t dim = 1u << 24 | (h - 1) << 12 | w;
  const uint32_t regs[][2] = {{0x117, 0x2},        {0x116, 0x3},          {0x11B, 0},
                              {0x11E, dim},        {0x06E, dim},          {0x11D, colour >> 3},
                              {0x11C, depth >> 3}, {0x112, 0xF}, {0x113, 0xF}, {0x114, 3}, {0x115, 3}};
  for (const auto& r : regs) put(g, r[0], r[1]);
}

}  // namespace

int main() {
  // The viewport's corners (the rule: x0 = round(k x), x1 = round(k (x + w))): the screens' whole
  // sizes, k = 1.6 (8/5) and 2 (2/1), exactly; 1/1 is the identity, also below 0.
  const auto top = [](int32_t v) { return targets::scaled(v, 8, 5); };
  CHECK(top(240) == 384 && top(400) == 640);
  CHECK(targets::scaled(240, 2, 1) == 480 && targets::scaled(320, 2, 1) == 640);
  for (int32_t v = -500; v <= 500; ++v) CHECK(targets::scaled(v, 1, 1) == v);
  // Rounded to nearest, halves away from zero: 1.6 x 1 = 1.6 -> 2, 1.6 x 3 = 4.8 -> 5, 1.6 x 2 =
  // 3.2 -> 3; 2.5 x 1 -> 3, 2.5 x -1 -> -3; 1.6 x -1 -> -2.
  CHECK(top(1) == 2 && top(3) == 5 && top(2) == 3);
  CHECK(targets::scaled(1, 5, 2) == 3 && targets::scaled(-1, 5, 2) == -3);
  CHECK(top(-1) == -2 && top(-3) == -5);
  // Two viewports that meet at 1x (x + w of one is x of the other) meet at the scale: both edges
  // are scaled(x + w), and each width is the difference, never negative.
  for (int32_t x = 0; x <= 400; ++x)
    for (int32_t w = 0; w <= 16; ++w) {
      const int32_t x0 = top(x), x1 = top(x + w);
      CHECK(x1 - x0 >= 0 && (w == 0 || x1 - x0 >= w));
    }

  const char* why = "";
  const bool opened = headless::open(&why);
  if (!opened) printf("no GLES 3.2 context: %s\n", why);
  CHECK(opened);
  printf("GL_RENDERER %s\n", headless::renderer());
  // At 1/1 the buffers are held at their memory size, the screens' sizes included.
  {
    pica::Gpu g;
    targets::Targets t(vram);
    CHECK(t.bound_scale().one() && t.bound_gl_width() == 0);
    setup_at(g, 240, 400, 0x18000000, 0x18100000);
    CHECK(t.bind(g) == pica::kNumRegs);
    CHECK(t.bound_scale().one() && t.bound_gl_width() == 240 && t.bound_gl_height() == 400);
  }

  // native_screens on: a pair of a screen's size, or twice it along the 240 axis, is held at the
  // panel's size (384x640 top, 480x640 bottom), at the scale per axis given; every other size
  // stays 1x.
  targets::native_screens = true;
  {
    const uint32_t sizes[][8] = {
        {240, 400, 384, 640, 8, 5, 8, 5}, {480, 400, 384, 640, 4, 5, 8, 5},
        {240, 320, 480, 640, 2, 1, 2, 1}, {480, 320, 480, 640, 1, 1, 2, 1},
        {16, 16, 16, 16, 1, 1, 1, 1},     {240, 240, 240, 240, 1, 1, 1, 1},
        {400, 240, 400, 240, 1, 1, 1, 1}, {480, 240, 480, 240, 1, 1, 1, 1},
        {240, 480, 240, 480, 1, 1, 1, 1}, {320, 400, 320, 400, 1, 1, 1, 1}};
    for (const auto& z : sizes) {
      pica::Gpu g;
      targets::Targets t(vram);
      setup_at(g, z[0], z[1], 0x18000000, 0x18100000);
      CHECK(t.bind(g) == pica::kNumRegs);
      CHECK(t.bound_gl_width() == z[2] && t.bound_gl_height() == z[3]);
      const targets::Scale k = t.bound_scale();
      CHECK(uint64_t(k.xn) * z[5] == uint64_t(z[4]) * k.xd && uint64_t(k.yn) * z[7] == uint64_t(z[6]) * k.yd);
    }
    // The viewport's corners along each axis at its own scale: a 480x400 viewport fills
    // the 384x640 buffer.
    const targets::Scale b = {4, 5, 8, 5};
    CHECK(targets::scaled_x(480, b) == 384 && targets::scaled_y(400, b) == 640);
    CHECK(targets::scaled_x(1, b) == 1 && targets::scaled_x(2, b) == 2 && targets::scaled_x(3, b) == 2);
    CHECK(targets::scaled_y(1, b) == 2 && targets::scaled_y(3, b) == 5);
  }
  // A screen-sized pair (both panels) loaded from VRAM and written back without a draw gives
  // VRAM's bytes back exactly, colour, depth and stencil (the load's nearest choice and the
  // read-back's are each other's inverse); GL holds each 1x pixel on the scaled pixels whose
  // centres fall in it.
  for (const uint32_t h : kScreens) {
    const uint32_t colour = 0x18000000, depth = 0x18100000, bytes = 240 * h * 4;
    uint8_t* before = static_cast<uint8_t*>(malloc(2 * size_t(bytes)));
    CHECK(before != nullptr);
    for (uint32_t i = 0; i < bytes; ++i) {
      vram[colour - pica::kVramPhysical + i] = uint8_t(i * 7 + (i >> 9));
      vram[depth - pica::kVramPhysical + i] = uint8_t(i * 13 + (i >> 11));
    }
    memcpy(before, vram + (colour - pica::kVramPhysical), bytes);
    memcpy(before + bytes, vram + (depth - pica::kVramPhysical), bytes);
    pica::Gpu g;
    targets::Targets t(vram);
    g.set_renderer(&t);
    setup_at(g, 240, h, colour, depth);
    CHECK(t.bind(g) == pica::kNumRegs);
    const targets::Scale k = t.bound_scale();
    const uint32_t gw = t.bound_gl_width(), gh = t.bound_gl_height();
    // GL pixel (X, Y) is 1x pixel (floor((X + 0.5) / k), ...), memory row h - 1 - y.
    uint32_t* gl = static_cast<uint32_t*>(malloc(size_t(gw) * gh * 4));
    CHECK(gl != nullptr);
    glReadPixels(0, 0, GLsizei(gw), GLsizei(gh), GL_RGBA, GL_UNSIGNED_BYTE, gl);
    CHECK(glGetError() == GL_NO_ERROR);
    for (uint32_t y = 0; y < gh; y += 7)
      for (uint32_t x = 0; x < gw; x += 3) {
        const uint32_t px = uint32_t((x + 0.5) * k.xd / k.xn), py = uint32_t((y + 0.5) * k.yd / k.yn);
        uint32_t v;
        memcpy(&v, vram + (colour - pica::kVramPhysical) + 4 * size_t(pica::tiled_index(px, h - 1 - py, 240)), 4);
        CHECK(gl[size_t(y) * gw + x] == __builtin_bswap32(v));
      }
    free(gl);
    // A draw that changes nothing, flushed, then read: the write-back runs.
    put(g, 0x111, 1);
    memset(vram + (colour - pica::kVramPhysical), 0, bytes);
    memset(vram + (depth - pica::kVramPhysical), 0, bytes);
    CHECK(t.sync(colour, bytes, false) && t.sync(depth, bytes, false));
    CHECK(memcmp(before, vram + (colour - pica::kVramPhysical), bytes) == 0);
    CHECK(memcmp(before + bytes, vram + (depth - pica::kVramPhysical), bytes) == 0);
    free(before);
  }
  // The reduction takes the scaled pixel that holds the 1x pixel's centre: at 8/5, 1x column x is
  // GL column floor(1.6 x + 0.8). Column 1 holds no 1x centre (1.6 x + 0.8 in [1, 2) has no
  // integer x), column 2 holds x = 1's (2.4): painting each alone shows only the second in memory.
  {
    const uint32_t colour = 0x18000000, depth = 0x18100000, bytes = 240 * 400 * 4;
    memset(vram + (colour - pica::kVramPhysical), 0, bytes);
    pica::Gpu g;
    targets::Targets t(vram);
    g.set_renderer(&t);
    setup_at(g, 240, 400, colour, depth);
    CHECK(t.bind(g) == pica::kNumRegs);
    glEnable(GL_SCISSOR_TEST);
    glScissor(1, 0, 1, 640);
    glClearColor(1, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glScissor(2, 0, 1, 640);
    glClearColor(0, 0, 1, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
    put(g, 0x111, 1);
    CHECK(t.sync(colour, bytes, false));
    uint32_t red = 0, blue = 0;
    for (uint32_t y = 0; y < 400; ++y)
      for (uint32_t x = 0; x < 240; ++x) {
        uint32_t v;
        memcpy(&v, vram + (colour - pica::kVramPhysical) + 4 * size_t(pica::tiled_index(x, y, 240)), 4);
        // VRAM bytes A, B, G, R as a little-endian word: red 0xFF0000FF, blue 0x0000FFFF.
        if (v == 0xFF0000FFu) ++red;
        if (v == 0x0000FFFFu && x == 1) ++blue;
      }
    CHECK(red == 0 && blue == 400);
  }
  // A DisplayTransfer from a scaled buffer runs in GL at its scale, its output held at k.
  // Plain, from a 240x400 buffer (384x640 out): nothing drawn, so once read, reduced to 1x, the
  // output is pica::display_transfer()'s of the buffer's 1x bytes (the load's and the reduction's
  // choices are inverse). screen_texture() gives the output's texture and its size; one loaded
  // from memory is at the screen's scale too, up nearest.
  {
    const pica::Transfer kinds[1] = {{240, 400, 240, 400, 0x1000}};
    const uint32_t src = 0x18000000, src_depth = 0x18100000, dst = 0x18200000;
    uint32_t seed = 4242;
    for (int kind = 0; kind < 1; ++kind) {
      const pica::Transfer& tr = kinds[kind];
      uint32_t in_bytes = 0, out_bytes = 0;
      CHECK(pica::transfer_sizes(tr, &in_bytes, &out_bytes));
      CHECK(out_bytes == 240 * 400 * 3);
      uint8_t* in = vram + (src - pica::kVramPhysical);
      for (uint32_t i = 0; i < in_bytes; ++i) in[i] = uint8_t((seed = seed * 1103515245u + 12345u) >> 16);
      static uint8_t ref[240 * 400 * 3];
      pica::display_transfer(tr, in, ref);
      uint8_t* out = vram + (dst - pica::kVramPhysical);
      memset(out, 0xA5, out_bytes);
      pica::Gpu g;
      targets::Targets t(vram);
      g.set_renderer(&t);
      setup_at(g, tr.in_w, 400, src, src_depth);
      CHECK(t.bind(g) == pica::kNumRegs);
      const uint32_t sw = t.bound_gl_width(), sh = t.bound_gl_height();
      CHECK(sw == tr.in_w * 8 / 5 && sh == 640);
      put(g, 0x111, 1);
      bool done = false;
      CHECK(t.transfer(tr, src, in_bytes, dst, out_bytes, &done) && done);
      CHECK(out[0] == 0xA5 && out[out_bytes - 1] == 0xA5);  // held in GL
      uint32_t gw = 0, gh = 0;
      const GLuint texture = t.screen_texture(dst, 400, 0, &gw, &gh);
      CHECK(texture != 0 && gw == 384 && gh == 640);
      CHECK(out[0] == 0xA5);  // presented without a read-back
      static uint8_t output[384 * 640 * 4];
      {
        GLuint fbo = 0;
        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
        glReadPixels(0, 0, 384, 640, GL_RGBA, GL_UNSIGNED_BYTE, output);
        CHECK(glGetError() == GL_NO_ERROR);
        glDeleteFramebuffers(1, &fbo);
      }
      uint32_t wrong = 0;
      CHECK(t.sync(dst, 1, false));
      for (uint32_t y = 0; y < 400; ++y)
        for (uint32_t x = 0; x < 240; ++x) {
          const uint8_t* m = out + 3 * (size_t(y) * 240 + x);
          const uint8_t* want = ref + 3 * (size_t(y) * 240 + x);
          if (memcmp(m, want, 3) != 0 && wrong++ == 0)
            printf("transfer kind %d pixel %u,%u: %02X%02X%02X, want %02X%02X%02X\n", kind, x, y,
                   m[0], m[1], m[2], want[0], want[1], want[2]);
        }
      CHECK(wrong == 0);
      {  // now in memory only: loaded from there at the top screen's scale
        const GLuint loaded = t.screen_texture(dst, 400, 0, &gw, &gh);
        CHECK(loaded != 0 && gw == 384 && gh == 640);
        GLuint fbo = 0;
        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, loaded, 0);
        static uint8_t rgba[384 * 640 * 4];
        glReadPixels(0, 0, 384, 640, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
        CHECK(glGetError() == GL_NO_ERROR);
        glDeleteFramebuffers(1, &fbo);
        // Texel (P, R): pixel floor((P + 0.5) / 1.6) of row floor((R + 0.5) / 1.6), R, G, B.
        for (uint32_t r = 0; r < 640; ++r)
          for (uint32_t p = 0; p < 384; ++p) {
            const uint32_t x = (2 * p + 1) * 5 / 16, y = (2 * r + 1) * 5 / 16;
            const uint8_t* m = out + 3 * (size_t(y) * 240 + x);
            const uint8_t* q = rgba + 4 * (size_t(r) * 384 + p);
            if (q[0] != m[2] || q[1] != m[1] || q[2] != m[0]) ++wrong;
          }
        CHECK(wrong == 0);
      }
    }
  }
  // Loaded from VRAM: GL pixel (X, Y) is 1x pixel (floor((X + 0.5) 5 / 4), floor((Y + 0.5) 5 / 8));
  // written back without a draw: memory pixel (x, y) is the GL pixel holding its centre,
  // floor((x + 0.5) 4 / 5) along x - so the 1x pixel m(x) = floor((g + 0.5) 5 / 4) of that GL
  // column g; along y (8/5) the load and the read-back are inverse. Colour, depth and stencil.
  {
    const uint32_t colour = 0x18000000, depth = 0x18100000, w = 480, h = 400, bytes = w * h * 4;
    uint8_t* before = static_cast<uint8_t*>(malloc(2 * size_t(bytes)));
    CHECK(before != nullptr);
    for (uint32_t i = 0; i < bytes; ++i) {
      vram[colour - pica::kVramPhysical + i] = uint8_t(i * 7 + (i >> 9));
      vram[depth - pica::kVramPhysical + i] = uint8_t(i * 13 + (i >> 11));
    }
    memcpy(before, vram + (colour - pica::kVramPhysical), bytes);
    memcpy(before + bytes, vram + (depth - pica::kVramPhysical), bytes);
    pica::Gpu g;
    targets::Targets t(vram);
    g.set_renderer(&t);
    setup_at(g, w, h, colour, depth);
    CHECK(t.bind(g) == pica::kNumRegs);
    const uint32_t gw = t.bound_gl_width(), gh = t.bound_gl_height();
    CHECK(gw == 384 && gh == 640);
    uint32_t* gl = static_cast<uint32_t*>(malloc(size_t(gw) * gh * 4));
    CHECK(gl != nullptr);
    glReadPixels(0, 0, GLsizei(gw), GLsizei(gh), GL_RGBA, GL_UNSIGNED_BYTE, gl);
    CHECK(glGetError() == GL_NO_ERROR);
    uint32_t wrong = 0;
    for (uint32_t y = 0; y < gh; ++y)
      for (uint32_t x = 0; x < gw; ++x) {
        const uint32_t px = (2 * x + 1) * 5 / 8, py = (2 * y + 1) * 5 / 16;
        uint32_t v;
        memcpy(&v, vram + (colour - pica::kVramPhysical) + 4 * size_t(pica::tiled_index(px, h - 1 - py, w)), 4);
        if (gl[size_t(y) * gw + x] != __builtin_bswap32(v)) ++wrong;
      }
    CHECK(wrong == 0);
    free(gl);
    put(g, 0x111, 1);
    memset(vram + (colour - pica::kVramPhysical), 0, bytes);
    memset(vram + (depth - pica::kVramPhysical), 0, bytes);
    CHECK(t.sync(colour, bytes, false) && t.sync(depth, bytes, false));
    for (int b = 0; b < 2; ++b) {
      const uint8_t* now = vram + ((b == 0 ? colour : depth) - pica::kVramPhysical);
      const uint8_t* was = before + size_t(b) * bytes;
      for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x) {
          const uint32_t gx = (2 * x + 1) * 4 / 10, m = (2 * gx + 1) * 5 / 8;
          if (memcmp(now + 4 * size_t(pica::tiled_index(x, y, w)),
                     was + 4 * size_t(pica::tiled_index(m, y, w)), 4) != 0)
            ++wrong;
        }
    }
    CHECK(wrong == 0);
    free(before);
  }
  // The top-screen transfer (480x400, 2x1 downscale into 240x400) from the 384x640 source, and
  // the same for a bottom-sized 480x320 (480x640): the output is held at the panel's size (8/5,
  // 2/1) and each output texel is the source texel of its place (no mean: the GL widths are
  // equal); memory pixel (x, y) once read is the output texel holding its 1x centre.
  for (const uint32_t rows : kScreens) {
    const uint32_t pw = rows == 400 ? 384 : 480, num = rows == 400 ? 8 : 2, den = rows == 400 ? 5 : 1;
    const pica::Transfer tr = {480, rows, 480, rows, 0x01001000};
    const uint32_t src = 0x18000000, src_depth = 0x18100000, dst = 0x18200000;
    uint32_t in_bytes = 0, out_bytes = 0;
    CHECK(pica::transfer_sizes(tr, &in_bytes, &out_bytes));
    CHECK(out_bytes == 240 * rows * 3);
    uint8_t* in = vram + (src - pica::kVramPhysical);
    uint32_t seed = 777 + rows;
    for (uint32_t i = 0; i < in_bytes; ++i) in[i] = uint8_t((seed = seed * 1103515245u + 12345u) >> 16);
    uint8_t* out = vram + (dst - pica::kVramPhysical);
    memset(out, 0xA5, out_bytes);
    pica::Gpu g;
    targets::Targets t(vram);
    g.set_renderer(&t);
    setup_at(g, 480, rows, src, src_depth);
    CHECK(t.bind(g) == pica::kNumRegs);
    CHECK(t.bound_gl_width() == pw && t.bound_gl_height() == 640);
    static uint8_t source[480 * 640 * 4];
    glReadPixels(0, 0, GLsizei(pw), 640, GL_RGBA, GL_UNSIGNED_BYTE, source);
    CHECK(glGetError() == GL_NO_ERROR);
    put(g, 0x111, 1);
    bool done = false;
    CHECK(t.transfer(tr, src, in_bytes, dst, out_bytes, &done) && done);
    CHECK(out[0] == 0xA5 && out[out_bytes - 1] == 0xA5);  // held in GL
    uint32_t gw = 0, gh = 0;
    const GLuint texture = t.screen_texture(dst, rows, rows == 400 ? 0 : 1, &gw, &gh);
    CHECK(texture != 0 && gw == pw && gh == 640);
    static uint8_t output[480 * 640 * 4];
    GLuint fbo = 0;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    glReadPixels(0, 0, GLsizei(pw), 640, GL_RGBA, GL_UNSIGNED_BYTE, output);
    CHECK(glGetError() == GL_NO_ERROR);
    glDeleteFramebuffers(1, &fbo);
    uint32_t wrong = 0;
    for (uint32_t r = 0; r < 640; ++r)
      for (uint32_t o = 0; o < pw; ++o)
        for (int c = 0; c < 3; ++c)
          if (output[4 * (size_t(r) * pw + o) + c] != source[4 * (size_t(639 - r) * pw + o) + c]) ++wrong;
    CHECK(wrong == 0);
    CHECK(t.sync(dst, 1, false));
    for (uint32_t y = 0; y < rows; ++y)
      for (uint32_t x = 0; x < 240; ++x) {
        const uint8_t* m = out + 3 * (size_t(y) * 240 + x);
        const uint8_t* q =
            output + 4 * (size_t((2 * y + 1) * num / (2 * den)) * pw + (2 * x + 1) * num / (2 * den));
        if (m[0] != q[2] || m[1] != q[1] || m[2] != q[0]) ++wrong;
      }
    CHECK(wrong == 0);
  }
  // A cropped transfer (flags bit 2: the first out_w of each in_w pixels, never with the 2x1
  // downscale, transfer.h) from a pair twice a screen's width, into a screen-sized output: the
  // output is held at the source's scale (480x400: 4/5 x 8/5, 480x320: 1/1 x 2/1), so once read
  // memory pixel (x, y) is the 1x source pixel (m(x), y) that its GL column holds - for 480x320
  // exactly pica::display_transfer()'s bytes - and the destination's bytes past the output are
  // untouched.
  for (const uint32_t rows : kScreens) {
    const pica::Transfer tr = {480, rows, 240, rows, 0x1004};
    const uint32_t src = 0x18000000, src_depth = 0x18100000, dst = 0x18200000;
    uint32_t in_bytes = 0, out_bytes = 0;
    CHECK(pica::transfer_sizes(tr, &in_bytes, &out_bytes));
    CHECK(out_bytes == 240 * rows * 3);
    uint8_t* in = vram + (src - pica::kVramPhysical);
    uint32_t seed = 31337 + rows;
    for (uint32_t i = 0; i < in_bytes; ++i) in[i] = uint8_t((seed = seed * 1103515245u + 12345u) >> 16);
    static uint8_t ref[240 * 400 * 3];
    pica::display_transfer(tr, in, ref);
    uint8_t* out = vram + (dst - pica::kVramPhysical);
    memset(out, 0xA5, out_bytes + 64);
    pica::Gpu g;
    targets::Targets t(vram);
    g.set_renderer(&t);
    setup_at(g, 480, rows, src, src_depth);
    CHECK(t.bind(g) == pica::kNumRegs);
    const targets::Scale k = t.bound_scale();
    put(g, 0x111, 1);
    bool done = false;
    CHECK(t.transfer(tr, src, in_bytes, dst, out_bytes, &done) && done);
    CHECK(out[0] == 0xA5);  // held in GL
    uint32_t gw = 0, gh = 0;
    CHECK(t.screen_texture(dst, rows, rows == 400 ? 0 : 1, &gw, &gh) != 0);
    printf("cropped 480x%u -> 240x%u: output held at %ux%u\n", rows, rows, gw, gh);
    CHECK(t.sync(dst, 1, false));
    uint32_t wrong = 0;
    for (uint32_t y = 0; y < rows; ++y)
      for (uint32_t x = 0; x < 240; ++x) {
        const uint32_t gx = (2 * x + 1) * k.xn / (2 * k.xd), m = (2 * gx + 1) * k.xd / (2 * k.xn);
        const uint8_t* got = out + 3 * (size_t(y) * 240 + x);
        const uint8_t* want = ref + 3 * (size_t(y) * 240 + m);
        if (memcmp(got, want, 3) != 0 && wrong++ == 0)
          printf("cropped 480x%u pixel %u,%u (m %u): %02X%02X%02X, want %02X%02X%02X\n", rows, x, y,
                 m, got[0], got[1], got[2], want[0], want[1], want[2]);
      }
    CHECK(wrong == 0);
    if (rows == 320) CHECK(memcmp(out, ref, out_bytes) == 0);
    for (uint32_t i = 0; i < 64; ++i) CHECK(out[out_bytes + i] == 0xA5);
  }
  // twice_screens: the screens' pairs at twice the screen's size along both axes (480x800 top,
  // 480x640 bottom), the 480-wide pairs at 1/1 x 2/1 (the supersampling dropped); every other size
  // stays 1x. Off again, the panels' sizes.
  targets::twice_screens = true;
  {
    const uint32_t sizes[][8] = {
        {240, 400, 480, 800, 2, 1, 2, 1}, {480, 400, 480, 800, 1, 1, 2, 1},
        {240, 320, 480, 640, 2, 1, 2, 1}, {480, 320, 480, 640, 1, 1, 2, 1},
        {16, 16, 16, 16, 1, 1, 1, 1},     {400, 240, 400, 240, 1, 1, 1, 1},
        {240, 480, 240, 480, 1, 1, 1, 1}, {320, 400, 320, 400, 1, 1, 1, 1}};
    for (const auto& z : sizes) {
      pica::Gpu g;
      targets::Targets t(vram);
      setup_at(g, z[0], z[1], 0x18000000, 0x18100000);
      CHECK(t.bind(g) == pica::kNumRegs);
      CHECK(t.bound_gl_width() == z[2] && t.bound_gl_height() == z[3]);
      const targets::Scale k = t.bound_scale();
      CHECK(uint64_t(k.xn) * z[5] == uint64_t(z[4]) * k.xd && uint64_t(k.yn) * z[7] == uint64_t(z[6]) * k.yd);
    }
  }
  // The top-screen transfer (480x400, 2x1 downscale into 240x400) at 2x: the output is held at
  // 480x800 (2/1 x 2/1), each output texel the source texel of its place; a 240x400 screen loaded
  // from memory is at 480x800 too, so the top is presented at one size. Memory once read keeps the
  // 1x layout: pixel (x, y) is the output texel holding its centre, (2x + 1, 2y + 1).
  {
    const pica::Transfer tr = {480, 400, 480, 400, 0x01001000};
    const uint32_t src = 0x18000000, src_depth = 0x18100000, dst = 0x18200000;
    uint32_t in_bytes = 0, out_bytes = 0;
    CHECK(pica::transfer_sizes(tr, &in_bytes, &out_bytes));
    uint8_t* in = vram + (src - pica::kVramPhysical);
    uint32_t seed = 4545;
    for (uint32_t i = 0; i < in_bytes; ++i) in[i] = uint8_t((seed = seed * 1103515245u + 12345u) >> 16);
    uint8_t* out = vram + (dst - pica::kVramPhysical);
    memset(out, 0xA5, out_bytes);
    pica::Gpu g;
    targets::Targets t(vram);
    g.set_renderer(&t);
    setup_at(g, 480, 400, src, src_depth);
    CHECK(t.bind(g) == pica::kNumRegs);
    CHECK(t.bound_gl_width() == 480 && t.bound_gl_height() == 800);
    static uint8_t source[480 * 800 * 4], output[480 * 800 * 4];
    glReadPixels(0, 0, 480, 800, GL_RGBA, GL_UNSIGNED_BYTE, source);
    CHECK(glGetError() == GL_NO_ERROR);
    put(g, 0x111, 1);
    bool done = false;
    CHECK(t.transfer(tr, src, in_bytes, dst, out_bytes, &done) && done);
    CHECK(out[0] == 0xA5 && out[out_bytes - 1] == 0xA5);  // held in GL
    uint32_t gw = 0, gh = 0;
    const GLuint texture = t.screen_texture(dst, 400, 0, &gw, &gh);
    CHECK(texture != 0 && gw == 480 && gh == 800);
    GLuint fbo = 0;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    glReadPixels(0, 0, 480, 800, GL_RGBA, GL_UNSIGNED_BYTE, output);
    CHECK(glGetError() == GL_NO_ERROR);
    glDeleteFramebuffers(1, &fbo);
    uint32_t wrong = 0;
    for (uint32_t r = 0; r < 800; ++r)
      for (uint32_t o = 0; o < 480; ++o)
        for (int c = 0; c < 3; ++c)
          if (output[4 * (size_t(r) * 480 + o) + c] != source[4 * (size_t(799 - r) * 480 + o) + c]) ++wrong;
    CHECK(wrong == 0);
    CHECK(t.sync(dst, 1, false));
    for (uint32_t y = 0; y < 400; ++y)
      for (uint32_t x = 0; x < 240; ++x) {
        const uint8_t* m = out + 3 * (size_t(y) * 240 + x);
        const uint8_t* q = output + 4 * (size_t(2 * y + 1) * 480 + 2 * x + 1);
        if (m[0] != q[2] || m[1] != q[1] || m[2] != q[0]) ++wrong;
      }
    CHECK(wrong == 0);
    // A top screen loaded from memory (no output held for it): 480x800, up nearest.
    uint8_t* other = vram + (0x18300000 - pica::kVramPhysical);
    memset(other, 0x3C, 240 * 400 * 3);
    CHECK(t.screen_texture(0x18300000, 400, 0, &gw, &gh) != 0 && gw == 480 && gh == 800);
  }
  targets::twice_screens = false;
  // screen_size (targets.h): the RG DS Plus's 1024x768 panels, both screens on the whole panel.
  // 240x400 at 16/5 and 64/25, the pair twice as wide at 8/5 and 64/25, the bottom at 16/5.
  {
    const uint32_t rgds[2][2] = {{384, 640}, {480, 640}};
    for (auto& z : targets::screen_size) z[0] = 768, z[1] = 1024;
    const uint32_t sizes[][8] = {
        {240, 400, 768, 1024, 16, 5, 64, 25}, {480, 400, 768, 1024, 8, 5, 64, 25},
        {240, 320, 768, 1024, 16, 5, 16, 5},  {480, 320, 768, 1024, 8, 5, 16, 5},
        {240, 240, 240, 240, 1, 1, 1, 1}};
    for (const auto& z : sizes) {
      pica::Gpu g;
      targets::Targets t(vram);
      setup_at(g, z[0], z[1], 0x18000000, 0x18100000);
      CHECK(t.bind(g) == pica::kNumRegs);
      CHECK(t.bound_gl_width() == z[2] && t.bound_gl_height() == z[3]);
      const targets::Scale k = t.bound_scale();
      CHECK(k.xn == z[4] && k.xd == z[5] && k.yn == z[6] && k.yd == z[7]);
    }
    memcpy(targets::screen_size, rgds, sizeof rgds);
  }
  targets::native_screens = false;
  return pass("native");
}
