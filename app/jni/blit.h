// The app's blit: where a 3DS screen's image goes on its window surface and the shaders that draw
// it there. app.cpp's present() uses them; tests/app/g_blit.cpp runs the same text on the host's
// GLES 3.2 and reads the pixels back.
#ifndef APP_JNI_BLIT_H
#define APP_JNI_BLIT_H

namespace blit {

// Where an image of `width` x `height` pixels (a 3DS screen: width x 240 at 1x; at native
// resolution the panel's own size) is drawn on a surface of `surface_w` x
// `surface_h`: x, y its corner counted from the surface's bottom left (GL's viewport), w x h its
// size.
struct Place {
  int x, y, w, h;
};

// Each screen is drawn at the largest size that fits its surface keeping its shape -
// scale = min(surface_w / width, surface_h / 240), not capped at 1 - centred. On the RG DS's
// 640x480 surfaces that is 1.6 for the top screen (400x240 -> 640x384, 48 px bars above and below)
// and 2.0 for the bottom one (320x240 -> 640x480, the whole panel). The sizes are computed in
// integers (w = width * surface_h / 240 when the height limits, else h = 240 * surface_w / width,
// each rounded down), so that an exact factor gives the exact size, never one pixel less. An image
// rendered at the panel's size (640x384, 640x480) gets the same place at scale 1: 1:1.
inline Place place(int surface_w, int surface_h, int width, int height = 240) {
  Place p;
  if (surface_w <= 0 || surface_h <= 0 || width <= 0 || height <= 0) return {0, 0, 0, 0};
  if (long(surface_w) * height >= long(surface_h) * width) {  // the height limits (or both)
    p.h = surface_h, p.w = int(long(width) * surface_h / height);
  } else {  // the width limits
    p.w = surface_w, p.h = int(long(height) * surface_w / width);
  }
  p.x = (surface_w - p.w) / 2, p.y = (surface_h - p.h) / 2;
  return p;
}

// With the guest's panel lever (bit 3 of --ei lever) the game draws the top screen with a view
// 1.25 times taller, squashed into its 400x240; the top is then drawn on the whole surface,
// stretched by each axis on its own (x 1.6, y 2.0 on the RG DS's 640x480 at 1x), which gives the
// scene back its shape and leaves no bars. The pixel rule below holds for each axis on its own. A
// surface of no size gets no place.
inline Place fill(int surface_w, int surface_h) {
  if (surface_w <= 0 || surface_h <= 0) return {0, 0, 0, 0};
  return {0, 0, surface_w, surface_h};
}

// The upscale is sharp (nearest) only. Each surface pixel shows the image pixel its centre falls
// in - surface pixel (dx, dy) of a w x h placement shows image pixel
// (floor((dx + 0.5) * width / w), floor((dy + 0.5) * 240 / h)), at 2.0 exact pixel doubling (pixel
// n on surface pixels 2n and 2n + 1).

// One quad covering the viewport; uv (0, 0) the image's top left, (1, 1) its bottom right.
constexpr const char* kVertex =
    "#version 300 es\n"
    "out vec2 uv;\n"
    "out vec2 tc;\n"
    "void main() {\n"
    "  vec2 p = vec2(gl_VertexID & 1, gl_VertexID >> 1);\n"
    "  uv = vec2(p.x, 1.0 - p.y);\n"  // image row 0 at the top of the viewport
    "  tc = vec2(p.y, p.x);\n"        // uv's place in the texture: (1 - uv.y, uv.x), kFragment
    "  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";
// Each fragment is the image pixel (x, y) (y from the top, size.y x size.x) that screen_shown()
// makes of the framebuffer's row x, pixel size.x - 1 - y, and fetches that texel of the screen's
// texture (session_screen_texture: texel (p, r) pixel p of row r; `size` its size, 240 x rows at
// 1x). The pixel is the one GL_NEAREST picks from uv on a size.y x size.x image; drawn at the
// image's own size (native resolution) that is the image's own pixel.
// With `reduce` 0 (the uniform's default) it is read through a GL_NEAREST sampler (app.cpp's
// present() binds one) at uv's place in the texture, `tc` from kVertex: (1 - uv.y, uv.x), whose
// nearest texel is (size.x - 1 - floor(uv.y * size.x), floor(uv.x * size.y)) wherever those
// products are not whole numbers. One read and no arithmetic per panel pixel, where computing
// that texel and fetching it with texelFetch gave the same picture.
// ASSUMPTION: the sampler's own arithmetic is exact to well under the smallest non-zero distance
// of a panel pixel's centre from a texel's edge in the layouts we ship (1/307 of a texel: the 480
// rows of the 800x480 top on its 614-pixel place on the RG DS Plus's 1024x768, where place()
// rounds 480 * 1024 / 800 = 614.4 down; 1/64 along x there, 1/2 at 1:1); flips if
// tests/app/g_blit.cpp or a capture of a panel shows a neighbour. A pixel centre exactly on a
// texel's edge (two rows of that top's place, or the native 640x384 filling 640x480 along y)
// reads either neighbour, as it did by floor() of a rounded product.
//
// `reduce` 1 (the 2x top's 800x480 on its 640x384 place): the image is larger than its place
// (`place`, the viewport's w x h). Each place pixel (ox, oy) covers the image area
// [ox, ox + 1) x rx by [oy, oy + 1) x ry, r = image size / place size, and shows the mean of the
// image pixels under it weighted by the area each covers (a box filter: at 1.25 each covers one or
// two pixels per axis, by quarters). Up to 4 pixels per axis, so r <= 3. With `reduce` 0 (the
// uniform's default) the text above runs unchanged.
//
// `reduce` 2 (--smooth 1): the image is smaller than its place along both axes. Each place pixel
// covers less than one image pixel per axis, so it lies in one image pixel or across the border
// of two; it shows the mean of those weighted by the area each covers, as `reduce` 1 does. A
// place pixel inside one image pixel shows that pixel unchanged: at 1.6 (5/8) four place pixels
// of eight are blends, at an exact 2.0 none. It is one fetch: the caller binds a sampler with
// GL_LINEAR and GL_CLAMP_TO_EDGE, and the fetch is placed between the two pixels' centres by the
// second one's share, which is the mean GL_LINEAR then takes.
// ASSUMPTION: GL_LINEAR interpolates between the two texel centres linearly with an 8-bit weight
// (a 1/256 step of 255 levels is one more level), and GL_CLAMP_TO_EDGE holds the edge pixels;
// flips if tests/app/g_blit.cpp or a capture of a panel shows a smoothed pixel more than 2 levels
// from the area mean.
constexpr const char* kFragment =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "uniform highp sampler2D image;\n"
    "uniform ivec2 size;\n"
    "uniform ivec2 place;\n"
    "uniform int reduce;\n"
    "in vec2 uv;\n"
    "in vec2 tc;\n"
    "out vec4 colour;\n"
    "void main() {\n"
    "  if (reduce == 0) {\n"
    "    colour = vec4(texture(image, tc).rgb, 1.0);\n"
    "    return;\n"
    "  }\n"
    "  if (reduce == 1) {\n"
    "    vec2 r = vec2(float(size.y), float(size.x)) / vec2(place);\n"
    "    vec2 o = floor(uv * vec2(place));\n"
    "    vec2 a = o * r, b = (o + 1.0) * r;\n"
    "    vec3 sum = vec3(0.0);\n"
    "    for (int j = 0; j < 4; ++j) {\n"
    "      float y0 = floor(a.y) + float(j);\n"
    "      float wy = min(b.y, y0 + 1.0) - max(a.y, y0);\n"
    "      if (wy <= 0.0) continue;\n"
    "      for (int i = 0; i < 4; ++i) {\n"
    "        float x0 = floor(a.x) + float(i);\n"
    "        float wx = min(b.x, x0 + 1.0) - max(a.x, x0);\n"
    "        if (wx <= 0.0) continue;\n"
    "        ivec2 q = clamp(ivec2(int(x0), int(y0)), ivec2(0), ivec2(size.y - 1, size.x - 1));\n"
    "        sum += wx * wy * texelFetch(image, ivec2(size.x - 1 - q.y, q.x), 0).rgb;\n"
    "      }\n"
    "    }\n"
    "    colour = vec4(sum / (r.x * r.y), 1.0);\n"
    "    return;\n"
    "  }\n"
    "  if (reduce == 2) {\n"
    "    vec2 r = vec2(float(size.y), float(size.x)) / vec2(place);\n"
    "    vec2 o = floor(uv * vec2(place));\n"
    "    vec2 f = floor(o * r);\n"
    "    vec2 at = f + 0.5 + max((o + 1.0) * r - (f + 1.0), vec2(0.0)) / r;\n"
    "    colour = vec4(texture(image, vec2(float(size.x) - at.y, at.x) / vec2(size)).rgb, 1.0);\n"
    "    return;\n"
    "  }\n"
    "  colour = vec4(0.0, 0.0, 0.0, 1.0);\n"
    "}\n";

// Whether an image of `width` x `height` drawn at `p` is reduced (kFragment's `reduce`): larger
// than its place along either axis.
inline bool reduces(const Place& p, int width, int height) { return width > p.w || height > p.h; }
// Whether it is smoothed when asked for (kFragment's `reduce` 2): smaller than its place along
// both axes.
inline bool smooths(const Place& p, int width, int height) { return width < p.w && height < p.h; }
// kFragment's `reduce` for an image of `width` x `height` drawn at `p`: `twice` the app runs
// --ei native 2 (the only setting that reduces), `smooth` the app was asked to smooth upscales.
inline int filter(const Place& p, int width, int height, bool twice, bool smooth) {
  if (twice && reduces(p, width, height)) return 1;
  return smooth && smooths(p, width, height) ? 2 : 0;
}
}  // namespace blit

#endif  // APP_JNI_BLIT_H
