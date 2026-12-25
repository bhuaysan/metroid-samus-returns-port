// The PICA200's colour and depth buffers as GL objects: an RGBA8 texture and a DEPTH24_STENCIL8
// texture on one framebuffer object, the size of FRAMEBUFFER_DIM. They are the GPU's framebuffer
// cache: loaded from the replay's image of VRAM when a draw binds buffers they do not hold. A
// flush marks what draws changed as owed to VRAM; VRAM gets those bytes, in the PICA's tiled
// layout, only when something else reads or writes VRAM there, when the draws move to buffers
// that share bytes with them, or at the end of a replay (the lazy write-back). So VRAM stays the
// one memory truth for every reader the replay has: each calls sync() first.
//
// The flush copies nothing: the write-back reads the buffers themselves, which hold the flushed
// bytes only while no draw follows the flush. So a reader of memory, an INVALIDATE or the end of
// a replay that meets a buffer flushed and then drawn into stops by name (stop_case()) instead of
// seeing the flushed bytes; a writer there stops as before.
//
// Up to kSurfaces buffers are held at once, each on its own, and a pair of them is a framebuffer
// object that joins a colour and a depth buffer, kSets of those kept. So draws that move between
// buffers sharing no byte (two screens), or to a pair that names a held buffer again (two colour
// buffers drawn with two depth buffers in turn), neither write the held ones back nor load them
// from VRAM; and a
// DisplayTransfer from a held colour buffer runs in GL (transfer()), its output a GL texture that
// the screens are presented from (screen_texture()) and that reaches memory, like the buffers,
// only when something reads or writes it there or at the end. A TextureCopy that takes whole tile
// rows of a held colour buffer runs in GL the same way (texture_copy()), its copy held in a texture
// that the cache of textures copies into the texture it samples (copies_in()). A tiled to tiled
// RGBA8 DisplayTransfer with the 2x2 downscale whose input tiles lie in owed held copies runs in
// GL too (transfer()); its output is held as a TextureCopy destination is (Copy), so the cache
// takes it through copies_in() and a reader of memory through sync() or finish(). Each reader and
// writer still calls sync() first, so it sees what it saw before.
#pragma once

#include <stdint.h>

#include <vector>

#include "pica.h"
#include "texunit.h"
#include "transfer.h"

namespace targets {

// The replay's linear heap: kFcramBytes from physical kFcramPhysical (the start of FCRAM;
// https://www.3dbrew.org/wiki/Memory_layout lists FCRAM at 0x20000000 of 0x08000000, and
// docs/titles/msr.md section 4 gives this title's LINEAR range 0x30000000-0x38000000, the same
// size).
constexpr uint32_t kFcramPhysical = 0x20000000, kFcramBytes = 0x08000000;

// Native resolution: render the screens at the RG DS panels' own pixel size. Off (the default),
// every pair of buffers is held at 1x. On, a pair whose memory size is a screen's, or twice a
// screen's along the 240 axis, is held in GL at that panel's size, turned (the top panel's
// 640x384 as 384x640, the bottom's 640x480 as 480x640): 240x400 at 8/5, 480x400 at 4/5 along x
// and 8/5 along y, 240x320 at 2/1, 480x320 at 1/1 along x and 2/1 along y (Targets::scale_of). A
// pair twice a screen's width is 2x supersampling along the 240 axis, halved by a DisplayTransfer:
// held at the panel's size, that supersampling is dropped and the transfer copies the GL pixels
// 1:1 (Targets::transfer()). Every other pair stays 1x. Set before the first bind and not changed
// while a Targets is in use.
extern bool native_screens;
// The size native_screens holds each screen at, in GL pixels: screen_size[screen][0] along the
// screen's 240 axis, [1] along its rows (400 the top's, 320 the bottom's). The default is the RG
// DS's placement, 384x640 and 480x640. On the RG DS Plus with both screens on 768x1024 (the panel
// turned), 240x400 is at 16/5 and 64/25, and 240x320 at 16/5. Not used with twice_screens. Set as
// native_screens is.
extern uint32_t screen_size[2][2];
// 2x: with native_screens on and twice_screens on, the same pairs are held at twice each screen's
// size along both axes instead of the panel's: 240x400 and 240x320 at 2/1 (480x800, 480x640),
// 480x400 and 480x320 at 1/1 along x and 2/1 along y (the supersampling dropped, as at the
// panel's size). The top's 800x480 is then larger than its 640x384 place. Off by default;
// meaningless with native_screens off. Set as native_screens is.
extern bool twice_screens;

// The size of a render target's GL buffers over its size in memory: GL pixels = memory pixels x
// xn / xd along x (memory's width, the screens' 240 axis) and x yn / yd along y (its rows). Guest
// memory always holds the 1x bytes in the 1x layout; only GL holds more pixels. 1/1 is the 1x
// renderer.
struct Scale {
  uint32_t xn = 1, xd = 1, yn = 1, yd = 1;
  bool one() const { return xn == xd && yn == yd; }
  static Scale k(uint32_t num, uint32_t den) { return {num, den, num, den}; }
};
// round(v x num / den), halves away from zero: a viewport's corner at the scale
// (x0 = round(k x), x1 = round(k (x + w))), so adjacent viewports meet without a gap.
inline int32_t scaled(int32_t v, uint32_t num, uint32_t den) {
  const int64_t a = 2 * int64_t(v) * num, b = 2 * int64_t(den);
  return int32_t(a >= 0 ? (a + den) / b : -((-a + den) / b));
}
inline int32_t scaled_x(int32_t v, Scale s) { return scaled(v, s.xn, s.xd); }
inline int32_t scaled_y(int32_t v, Scale s) { return scaled(v, s.yn, s.yd); }

// Told of each range of memory the targets write: what was made from those bytes, such as the
// texture cache's decoded textures, is no longer what memory holds.
class Watcher {
 public:
  virtual void written(uint32_t addr, uint32_t size) = 0;  // physical

 protected:
  ~Watcher() = default;
};

class Targets final : public pica::Renderer {
 public:
  // `vram`: the replay's image of VRAM, pica::kVramBytes bytes from physical pica::kVramPhysical;
  // `fcram` (or nullptr): its linear heap, kFcramBytes from physical kFcramPhysical. A transfer
  // into memory that is not given runs on the CPU (transfer()).
  explicit Targets(uint8_t* vram, uint8_t* fcram = nullptr) : vram_(vram), fcram_(fcram) {}
  Targets(const Targets&) = delete;
  Targets& operator=(const Targets&) = delete;
  ~Targets();

  // For a draw, with a current GLES 3.2 context (headless::open): binds the framebuffer object
  // of the buffers the registers name, loading them from VRAM when they are not held, and marks
  // the buffers the draw may write (COLORBUFFER_WRITE, DEPTHBUFFER_WRITE) as changed. Buffers
  // held that share a byte with the new ones, but are not the same buffer (kind, address and
  // size), are written back (what a flush left) and dropped first; when kSurfaces buffers are
  // held, the ones bound longest ago are. A buffer at another height in the same place (kind,
  // address, width and scale) takes the rows both have from a held or set-aside surface in GL
  // and loads only the rows it lacks from VRAM; a set-aside copy stays held and owed to VRAM.
  // At another scale (native_screens: a screen's 400 and 320 rows) the shared rows are resampled
  // in GL to the values a load from VRAM would give them (resample()), unless VRAM is current and
  // a clear gives the whole buffer. Through VRAM, and named in the uploads counted (profile.h,
  // kUploadedLoads), go: shared rows that do not end on a GL row, other bytes owed to VRAM there,
  // and a depth buffer on a GPU where no conversion of resample() is exact.
  // Returns pica::kNumRegs, or
  // the register to stop at: pica::framebuffer()'s, or, while a changed buffer is held
  // unflushed, the first of COLORBUFFER_LOC, DEPTHBUFFER_LOC, FRAMEBUFFER_DIM that names other
  // buffers.
  uint32_t bind(const pica::Gpu& gpu);

  // FRAMEBUFFER_FLUSH: marks each changed buffer of the pair bound last as owed to VRAM, to be
  // written there later from the buffer itself, and holds it as unchanged; with none changed,
  // nothing is done and no register is read. FRAMEBUFFER_INVALIDATE: changes not flushed are lost
  // ("it does not flush the cache"): what earlier flushes left is written to VRAM and the pair is
  // no longer held; when a buffer that owes a flush's bytes was drawn into since, it stops at
  // 0x110 with stop_case() set. With no change held, GL already holds what VRAM holds, and
  // nothing is done.
  bool flush(const pica::Gpu& gpu, uint32_t* stop) override;
  bool invalidate(const pica::Gpu& gpu, uint32_t* stop) override;

  // Before anything else reads (`write` false) or writes (`write` true) the physical range
  // [addr, addr + size) of VRAM or the linear heap: a DisplayTransfer's source or destination,
  // a MEMORY record of a recording, a texture, vertices, indices, a screen. Writes back what a
  // flush left in each pair held that has a buffer in the range; before a write there, the pair
  // is also no longer held, so that the next bind loads what was written. A transfer's output
  // held in GL in the range reaches memory first; a write that covers all of it drops it
  // instead. A write whose `bytes` (or nullptr: not known) repeat one 32-bit word and cover
  // the whole of a held buffer not drawn into since its last flush (a MemoryFill) clears that
  // buffer in GL to the word instead: it stays held, and what it owed VRAM is the write's to
  // give. A depth buffer only when the word's depth is 0 or 0xFFFFFF (exact in GL). A reader that
  // samples memory as the image of texture unit `texture` (or nullptr: not a texture) leaves a
  // copy held in GL that copies_in() gives for it where it is: the cache of textures takes it in
  // GL. Returns false, changing nothing, when `write` meets a held buffer while
  // draws are not flushed; when a reader meets a pair whose buffer owes a flush's bytes and was
  // drawn into since, with stop_case() set; or when GL fails.
  // Every writer of memory outside this class calls it with `write` set before it writes: that
  // is also how the 2x2 downscale's source textures learn which tiles to upload again
  // (forget_source()). `one_word`: whether `bytes` are one 32-bit word repeated, 1 or 0 from a
  // caller that knows, -1 to look here.
  bool sync(uint32_t addr, uint32_t size, bool write, const uint8_t* bytes = nullptr,
            const pica::TexUnit* texture = nullptr, int one_word = -1);

  // Apply a MEMORY record, including the sync before the write. A known fill can reuse
  // identical bytes already in VRAM. For word-sized VRAM fills with one_word == 1
  // only the first four bytes are required. The caller still notifies texture and screen readers.
  bool write_record(uint32_t addr, uint32_t size, const uint8_t* bytes, int one_word);

  // A TextureCopy (pica::texture_copy's, transfer.h) of `in_bytes` from physical `src` to
  // `out_bytes` at `dst`, which do not overlap. When its source is exactly the colour buffer of a
  // held pair, flushed, not drawn into since and not yet in VRAM (as transfer() asks), and the
  // copy takes it whole as rows of tiles (gaps used; the input line one row of the buffer's
  // tiles, no input gap; the output line as wide, its gap whole tiles), and nothing else held in
  // GL shares a byte with the source or a held buffer with the destination, it runs in GL: the
  // buffer, reduced to 1x on the GPU, goes into a texture of its own that holds the destination
  // until sync() or finish() lays it out in memory with its gaps; *done is set. Otherwise
  // nothing is done and *done is cleared: the caller syncs and runs it on the CPU. False when GL
  // fails (gl_failure()) or sync() of the destination fails.
  bool texture_copy(const pica::TextureCopy& c, uint32_t src, uint32_t in_bytes, uint32_t dst,
                    uint32_t out_bytes, bool* done);
  // A copy held in GL as the cache of textures takes it: `texture` (RGBA8, 1x, nearest) holds
  // `width` x `height` pixels, its GL row y the memory row height - 1 - y; it goes to (x, y) of
  // GL level 0 of a texture loaded with GL's t = 0 at the last row in memory (textures.h).
  // `made` grows with each copy made.
  struct HeldCopy {
    uint32_t texture, x, y, width, height;
    uint64_t made;
  };
  // The copies held in GL that lie in the first level of unit `t`'s image as whole rows of its
  // tiles (an RGBA8 image as wide as the copy's output line with its gap), oldest first: up to
  // `max` into `out`; returns how many.
  int copies_in(const pica::TexUnit& t, HeldCopy* out, int max) const;

  // A DisplayTransfer (pica::display_transfer's, transfer.h) of `in_bytes` from physical `src`
  // to `out_bytes` at `dst`, which do not overlap. A source held at a scale gives an output held
  // at that scale (targets.cpp, kTransferFragment; a halved source twice a screen's width: at the
  // panel's size, transfer()). When its source is a colour buffer held at `src`, width t.in_w and
  // its scale, flushed, not drawn into since and not yet in VRAM, whose held rows contain all
  // the input rows the transfer reads - its first out_h - (memory row r is GL row gh - 1 - r: the
  // input's rows lie at the top of the held texture in memory order), and nothing else held in GL
  // shares a byte with those rows of the
  // source or a held buffer with the destination, a tiled RGBA8 to linear RGB8 transfer runs in
  // GL: from the top rows of that buffer into a texture that holds the output until sync() or
  // finish() writes it to memory; *done is set. A tiled to tiled RGBA8 to RGBA8 transfer with the
  // 2x2 downscale whose input tiles lie in owed held copies (whole tile rows of an RGBA8 copy, its
  // tile-row stride the transfer's) runs in GL as well: bytes the copies cover come from their
  // textures, the rest from memory, into a Copy held like a TextureCopy's destination until sync()
  // or finish(); *done is set. A held source that lacks some of those rows, a set-aside copy, a held
  // copy of any other shape, or any other transfer shape runs on the CPU. A tiled RGBA4 to linear
  // RGBA4 transfer, and a tiled to tiled RGBA8 to RGBA8 transfer with the 2x2 downscale, from such
  // a held colour-buffer source stop by name (stop_case()) instead of running on the CPU.
  // Otherwise nothing is done and *done is cleared: the caller syncs and runs it on the CPU.
  // False when GL fails (gl_failure()) or it stops by name (stop_case()).
  bool transfer(const pica::Transfer& t, uint32_t src, uint32_t in_bytes, uint32_t dst,
                uint32_t out_bytes, bool* done);

  // For the counts (profile.h, Tally): who makes the next sync(), a string that outlives it; a
  // read-back it causes is counted under it. Without one, sync() names it by its arguments.
  void asked_by(const char* who) { asker_ = who; }
  // After transfer() or texture_copy() returned with *done false: what kept it from GL.
  const char* declined() const { return declined_; }

  // The screen whose framebuffer is `rows` rows of 240 pixels B, G, R at physical `addr`
  // (replay.h, session_screen) as a GL texture 240 x `rows`: texel (p, r) pixel p of row r,
  // R, G, B in r, g, b. The texture of a transfer output held in GL that is exactly that
  // framebuffer, else one of `screen`'s own (0 or 1) loaded from memory after a sync. 0 when the
  // framebuffer is not in the memory the targets were given, or GL fails (gl_failure()). Valid
  // until the next call of anything here. Its GL size goes to *gl_w x *gl_h (each may be
  // nullptr): 240 x `rows` at 1x; with native_screens on, the screen's at its panel's scale
  // (scale_of(240, rows)), a texture from memory loaded up nearest, texel (P, R) then the 1x pixel
  // (floor((P + 0.5) / k), floor((R + 0.5) / k)).
  uint32_t screen_texture(uint32_t addr, uint32_t rows, int screen, uint32_t* gl_w = nullptr,
                          uint32_t* gl_h = nullptr);

  // The end of a replay: writes back everything a flush left and every transfer output held in
  // GL. False when GL fails, and false with stop_case() set when a buffer that owes a flush's
  // bytes was drawn into since: that buffer is not written, everything else is.
  bool finish();

  // The renderer's part of a savestate: after finish(), VRAM and the linear heap hold everything
  // GL holds, but for draws not flushed yet - a buffer drawn into since the last
  // FRAMEBUFFER_FLUSH, whose pixels are in GL alone. Their reason, or nullptr when there are none
  // and finish() makes memory the whole picture (a load then binds buffers from memory).
  const char* save_refusal() const;

  // Draw-once (once.h, once_targets.cpp). True when bytes of [addr, addr + size) may not be in
  // memory yet: GL holds them.
  bool pending(uint32_t addr, uint32_t size) const;
  // The colour (or depth and stencil) buffer of `width` x `height` pixels at `to` takes the
  // content of the one at `from`, which does not overlap it: in GL, owed to memory as a flush's
  // bytes are, when GL holds `from`; else in memory after a sync, with *by_memory set. With
  // `swap`, the caller writes all of `from`'s bytes next: the two exchange their GL textures
  // instead of copying. False when GL fails (gl_failure()) or a sync() refuses.
  bool mirror(bool depth, uint32_t from, uint32_t to, uint32_t width, uint32_t height, bool swap,
              bool* by_memory);
  // A draw into the buffers the registers name is left out. What bind() would have done for
  // them that a later reader depends on is done: a buffer that owes VRAM a flush's bytes from a
  // pair with another partner has them set aside in GL (set_aside()), so that a bind at another
  // height takes its rows in GL instead of reading them back. False when GL fails.
  bool passed_over(const pica::Gpu& gpu);

  // After sync(), bind(), invalidate(), transfer(), screen_texture() or finish() failed: what GL
  // could not do (a name, e.g. "the depth/stencil read-back's shader does not compile"), or
  // nullptr when the failure was not GL's (sync()'s write over draws not flushed). Cleared by
  // each of them.
  const char* gl_failure() const { return gl_failure_; }

  // After bind(), invalidate() or sync() failed in GL (gl_failure() set; flush() makes no GL
  // call): the whole line "GL: <site> 0x<glGetError value> frame <frame>: <what>" into `buf`
  // (site: "bind", "invalidate" or "sync", the call the draw or write met it in; the value 0x0000
  // when GL raised no error, e.g. out of memory or an incomplete framebuffer), and true; else
  // false and `buf` is not touched. The replay prints it as a FAIL, not as the STOP of the
  // register the call stops at.
  bool gl_line(char* buf, size_t size, uint32_t frame) const;

  // After invalidate(), sync() or finish() returned false for the caller's reason, not GL's: the
  // case it stopped at, named after "pica: STOP ", else nullptr. Cleared by each call that clears
  // gl_failure().
  const char* stop_case() const { return stop_case_; }
  // Clear after a draw left out in the player's mode, so that a later stop of another kind is
  // not named by this draw's case.
  void forget_stop_case() { stop_case_ = nullptr; }

  // The depth/stencil read-back on `count` values in a texture of its own: depth first + i * step
  // (mod 2^24), stencil 255 minus its low byte, uploaded, read back through the pass and
  // compared. False with gl_failure() naming the first value that came back changed (or the GL
  // failure). Needs a current GLES 3.1 context; holds no buffers. Chooses the pass's depth
  // conversion first if none is chosen yet, as the first depth read-back of a Targets does;
  // tests/pica/g_targets runs it on all 2^24 depths on the host. depth_conversion(): the one
  // chosen, -1 none.
  int depth_conversion() const { return depth_model_; }
  bool depth_check(uint32_t first, uint32_t count, uint32_t step);
  // The same for the resample to another scale (resample()): `count` values written by its pass
  // into a second texture and compared, stencil bit by bit. Chooses its conversion first.
  bool resample_check(uint32_t first, uint32_t count, uint32_t step);

  // `watcher` (not owned, or nullptr) is told of every write to memory, after it is done.
  void watch(Watcher* watcher) { watcher_ = watcher; }
  // `fn(ctx)` (or nothing, with nullptr) runs first in every call of this class that can run GL
  // work of its own and is not made from inside a draw - invalidate, sync, transfer,
  // screen_texture, finish, depth_check - so that a caller that holds a draw makes it before
  // them, in the order the caller gave them. flush() runs none (it marks the buffers owed),
  // bind() and tag() are called by the draw itself.
  void before_gl(void (*fn)(void*), void* ctx) { before_ = fn, before_ctx_ = ctx; }
  // A repeat of the draw before (Pipeline, repeats) goes into the pair bind() bound
  // last, still bound: its marks of a draw are set as bind() sets them, with no GL call. False
  // (nothing changed) when bind() would do more: the pair not held, or other buffers than its.
  bool redraw(const pica::Gpu& gpu);

  // How many of this class's own passes (the depth/stencil read-back, the transfer) have run.
  // Each puts back the state it saved, but glEnable(GL_BLEND) enables the blend of every draw
  // buffer, so a caller that keeps GL state of its own sets it again.
  uint32_t state_restores() const { return restores_; }
  // The framebuffer object bind() bound last, 0 none (profile.h, DrawChanges).
  uint32_t bound_fbo() const { return current_ >= 0 ? set_[current_].fbo : 0; }
  // The scale and the GL size of the buffers bind() bound last (1/1 and 0 x 0 for none): a
  // draw's viewport and the pipeline's record of unknown alpha (tag()) are at that size.
  Scale bound_scale() const { return current_ >= 0 ? set_[current_].scale : Scale(); }
  uint32_t bound_gl_width() const { return current_ >= 0 ? set_[current_].gw : 0; }
  uint32_t bound_gl_height() const { return current_ >= 0 ? set_[current_].gh : 0; }

  // Attaches `texture`, an R8 texture the GL size of the colour buffer bind() bound last
  // (bound_gl_width() x bound_gl_height()), or 0 for none, to that pair's framebuffer object at
  // colour attachment 1, with the draw buffers attachments 0 and 1, or 0 alone. It records where
  // that buffer's alpha was left unknown; nothing here reads or writes it. Call after bind().
  void tag(uint32_t texture);

  // kSets framebuffer objects, each joining a held colour and a held depth buffer (a pair);
  // kSurfaces buffers held in GL, each on its own (targets.cpp, bind()).
  static constexpr int kSets = 8, kSurfaces = 8, kOutputs = 8, kCopies = 8;

 private:
  // A buffer as GL holds it: colour (RGBA8) or depth and stencil (DEPTH24_STENCIL8), `width` x
  // `height` in memory at physical `addr`, gw x gh in GL, `scale` the one between. One buffer of
  // memory is held at most once: a pair that names it again uses the same surface.
  struct Surface {
    bool depth = false;  // its kind; `texture` is of that kind's format
    uint32_t addr = 0, width = 0, height = 0, gw = 0, gh = 0, texture = 0;
    Scale scale;
    // Held; changed by a draw since the last flush; flushed, and those bytes not yet written to
    // VRAM.
    bool held = false, changed = false, unwritten = false;
    // Set aside (set_aside()): a copy of a buffer's flushed bytes that owes VRAM them in the
    // buffer's place; held in no pair, never bound. A bind at another height may take the rows
    // both have from it, keeping it held and owed.
    bool aside = false;
    uint64_t used = 0;  // when a pair with it was bound last (bind()'s count)
    uint64_t pair = 0;  // the Set::made of the pair bound with it last, 0 none
    // profile::LoadCause that dropped the last buffer held here, -1 before its first load: the
    // cause of the next load into this surface (targets.cpp, profile.h).
    int drop = -1;
    // Every pixel is `value` (as clear_colour() or clear_depth() took it) since a clear, with no
    // draw or other write since: a copy of its rows is then a clear.
    bool one_value = false;
    uint32_t value = 0;
    // A depth buffer's stencil value when every pixel has the same, else -1: what a resample to
    // another scale writes in one go (resample()). Draws change it only with the stencil test on.
    int stencil = -1;
    // The clear that makes it so is not made in GL yet: the texture holds something else. Made
    // (realize()) before the texture is read or drawn into, at the latest when a pair with it is
    // bound, and never for a buffer that is filled again or given up first.
    bool due = false;
    // A new number at every write of the texture's pixels: equal numbers, equal pixels.
    uint64_t content = 0;
  };
  // A pair of held buffers (colour surf[0], depth and stencil surf[1]) joined by a framebuffer
  // object. Held while both surfaces are and hold the buffers `fb` names.
  struct Set {
    pica::Framebuffer fb = {};
    bool held = false;
    int surf[2] = {-1, -1};
    // The framebuffer object draws go to; width x height the buffers' size in memory
    // (FRAMEBUFFER_DIM), gw x gh their size in GL, `scale` the one between (their surfaces').
    uint32_t fbo = 0, width = 0, height = 0, gw = 0, gh = 0;
    uint32_t attached[2] = {};  // the textures at its attachments 0 and depth/stencil, 0 none
    Scale scale;
    uint32_t tag = 0;    // the texture at colour attachment 1 (tag()), 0 none
    uint64_t bound = 0;  // when it was bound last (bind()'s count)
    uint64_t made = 0;   // which pair it holds: a new count each time it takes other buffers
  };
  // A transfer's output in GL: `bytes` at physical `addr`, `width` pixels by `rows` in memory,
  // gw x gh in GL (its source's `scale`), owed to memory while `owed`.
  struct Output {
    uint32_t addr = 0, bytes = 0, width = 0, rows = 0, texture = 0, fbo = 0, gw = 0, gh = 0;
    Scale scale;
    bool owed = false;
    // Written out with the texel the source's own reduction would take on a border (targets.cpp,
    // kDownFragment).
    bool mirrored = false;
    uint64_t made = 0;
    // The Surface::content and the transfer's flags the texture holds the output of, 0 none.
    uint64_t content = 0;
    uint32_t flags = 0;
  };
  uint8_t* memory(uint32_t addr, uint32_t size) const;
  // Whether a held buffer, an owed output or an owed copy shares a byte with the range.
  bool holds(uint32_t addr, uint32_t size) const;
  // sync() without forget_source(): for writes where we know when memory actually changes.
  bool sync_held(uint32_t addr, uint32_t size, bool write, const uint8_t* bytes,
                 const pica::TexUnit* texture, int one_word = -1);
  // The scale of a colour/depth pair of w x h pixels in memory.
  static Scale scale_of(uint32_t w, uint32_t h);
  uint32_t moved(const Set& s, const pica::Framebuffer& fb) const;
  // A single known fill covers the whole range in VRAM.
  bool filled(uint32_t addr, uint32_t size) const;
  // True when the `size` bytes of VRAM at `addr` repeat one 32-bit word that a clear gives GL
  // exactly (depth: only 0 and 0xFFFFFF); the word in *word, when not nullptr.
  bool clear_word(uint32_t addr, uint32_t size, bool depth, uint32_t* word) const;
  Surface& surf(const Set& s, int i) { return surf_[s.surf[i]]; }
  const Surface& surf(const Set& s, int i) const { return surf_[s.surf[i]]; }
  bool changed(const Set& s) const { return surf(s, 0).changed || surf(s, 1).changed; }
  // `u` is no longer held (profile::LoadCause `cause`), nor any pair with it.
  void drop(int u, int cause);
  // Copies `surf_[u]`, which owes VRAM a flush's bytes, in GL into a surface of its own that owes
  // them in its place (Surface::aside), not one of `keep[2]` nor of `keep_surf` when not nullptr;
  // `surf_[u]` then owes nothing.
  bool set_aside(int u, const int keep[2], const bool* keep_surf, const char* why);
  // Gives up the set-aside surface `u`: what it owed is superseded.
  void release(int u);
  // Whether surface `k` takes a new buffer of this shape rather than surface `than`.
  bool better_slot(int k, int than, bool depth, uint32_t gw, uint32_t gh) const;
  // (Re)allocates surface `x`'s texture as a buffer of its kind at gw x gh.
  void allocate(Surface& x, bool depth, uint32_t gw, uint32_t gh);
  // Marks what a draw with `fb`'s write masks does to the pair's buffers.
  void drawn(Set& s, const pica::Framebuffer& fb);
  // Writes what a flush left in `u` to VRAM.
  bool write_back(Surface& u);
  // Clears the colour surface `u` in GL to the GL word `rgba` (R in its low byte). With
  // `loading` (bind()'s load) no error is checked here and only the draw framebuffer is bound.
  // `in`: a framebuffer object that has `u` attached already, or 0 for one of this class's own.
  // With `rows`, only GL rows y to y + rows - 1; `u` is then not of one value, which the caller
  // marks.
  bool clear_colour(Surface& u, uint32_t rgba, bool loading = false, uint32_t in = 0,
                    uint32_t y = 0, uint32_t rows = 0);
  // Clears the depth surface `u` in GL to the VRAM word `word` (depth 0 or 0xFFFFFF only).
  bool clear_depth(Surface& u, uint32_t word, bool loading = false, uint32_t in = 0,
                   uint32_t y = 0, uint32_t rows = 0);
  // Makes the clear `u` is due, in `in` as clear_colour() takes it. In a framebuffer object of a
  // pair (`in` not 0) it is bind()'s, checked there.
  bool realize(Surface& u, uint32_t in = 0);
  // `u` owes VRAM a flush's bytes and was drawn into since.
  static bool after_flush(const Surface& u) { return u.unwritten && u.changed; }
  bool write_output(Output& o);
  // A tiled image held in GL as a TextureCopy destination (texture_copy()) or the output of a
  // 2x2 downscale (transfer()): `width` x `height` pixels at 1x in `texture`, owed to memory at
  // `addr` (`bytes`, the copy's span), each row of tiles `stride` bytes after the one before.
  struct Copy {
    uint32_t addr = 0, bytes = 0, width = 0, height = 0, stride = 0, texture = 0, fbo = 0;
    bool owed = false;
    uint64_t made = 0;
    // A number for the texels the texture holds, 0 not known: the Surface::content it holds the
    // reduction of, or one of its own for a 2x2 downscale's output.
    uint64_t content = 0;
    // For a 2x2 downscale's output, all it was made from (down2_input()), else empty.
    std::vector<uint8_t> input;
  };
  bool write_copy(Copy& c);
  // A part of the input of a 2x2 downscale that a held copy covers: its texture's place in the
  // input image.
  struct Part {
    int k;
    uint32_t x, y;
  };
  // Everything the downscale's output is made from, into `input`: the input's size, each held
  // copy's texels and place in the order they are drawn, and the bytes of the tiles of memory no
  // copy covers. Empty when the texels of a copy are not known.
  void down2_input(const pica::Transfer& t, uint32_t src, const Part* parts, int n,
                   std::vector<uint8_t>* input) const;
  std::vector<uint8_t> down2_next_;  // the input of the downscale at hand
  // A tiled to tiled RGBA8 to RGBA8 transfer with the 2x2 downscale from held copies
  // (transfer()): the source assembly and the downscale pass into a Copy. True with *done set
  // when GL held the output; true with *done clear when the shape runs on the CPU; false on a GL
  // failure.
  bool transfer_downscale2(const pica::Transfer& t, uint32_t src, uint32_t in_bytes, uint32_t dst,
                           uint32_t out_bytes, bool* done);
  // A source texture of the 2x2 downscale: the input image of `width` x `height` pixels at
  // physical `addr` as GL pixels (RGBA8, immutable storage), GL row y the memory row
  // height - 1 - y. `from_memory` holds one byte for each 8x8 tile of the input, in memory's
  // order: 1 while the texture's tile holds what was uploaded from memory and memory there has
  // not been written since; 0 for a tile never uploaded, written since, or drawn over by a copy.
  struct Source {
    uint32_t addr = 0, width = 0, height = 0, texture = 0;
    uint8_t* from_memory = nullptr;
    uint64_t used = 0;
  };
  // The source texture for that input, the one it had when there is one, else a free one, else
  // the one used longest ago. Under save(); nullptr when out of memory.
  Source* source(uint32_t addr, uint32_t width, uint32_t height);
  // Memory in [addr, addr + size) is written: forget overlapping fills and source tiles.
  void forget_source(uint32_t addr, uint32_t size);
  // Converts and uploads into `s`, bound on the active unit, the tiles that are 0 in
  // `from_memory` and marks them 1. False when out of memory.
  bool upload_source(Source& s);
  // `c` lies in the first level of `t`'s image as copies_in() says.
  static bool fits(const Copy& c, const pica::TexUnit& t);
  // `texture` holds w x h memory pixels at `scale`; `linear` gets w x h words, each the texel
  // that holds the 1x pixel's centre (targets.cpp, kPackFragment).
  bool read_depth_stencil(uint32_t texture, uint32_t w, uint32_t h, Scale scale, uint32_t* linear);
  // The same for the RGBA8 `texture`: its w x h pixels at 1x reduced on the GPU (kDownFragment),
  // then read, RGBA bytes per pixel, GL's rows from its first.
  // With `into` not 0 the reduction goes into that framebuffer object (RGBA8, w x h) instead and
  // nothing is read; `linear` may then be nullptr.
  bool read_colour(uint32_t texture, uint32_t w, uint32_t h, Scale scale, uint32_t* linear,
                   uint32_t into = 0, bool mirrored = false);
  // One of the kPacks RGBA8 targets at w x h, (re)allocated when none is; under save().
  int pack_target(uint32_t w, uint32_t h);
  // Gives the GL rows y to y + rows - 1 of `x` the values that the way through memory gives a
  // buffer of x's place and scale from `f`, a buffer of the same address and width at another
  // height and scale: for each GL pixel of x the 1x pixel it holds after a load (upscale()),
  // and of that 1x pixel the texel of f a read-back takes (kPackFragment, kDownFragment). Memory
  // row r is GL row height - 1 - r at 1x in both. Depth is written through gl_FragDepth
  // (resample_model()), stencil as one value when f has one, else bit by bit; no read-back.
  bool resample(const Surface& f, Surface& x, uint32_t y, uint32_t rows);
  // resample()'s passes, from texture `from` at `fs` into `to` (to_w x to_h) at `ts`, 1x rows
  // of `from` offset by `off`; depth and stencil with `depth`, `stencil` the one value or -1.
  bool resample_pass(bool depth, uint32_t from, Scale fs, uint32_t to, uint32_t to_w,
                     uint32_t to_h, Scale ts, int off, uint32_t y, uint32_t rows, int stencil);
  // Chooses, once, the float resample() writes as gl_FragDepth for the depth n: one whose
  // round trip gives a sample back exactly on this GPU. False when none does (depth then goes
  // through memory between scales).
  bool resample_model();
  bool resample_sample(uint32_t first, uint32_t count, uint32_t step);
  // gl_ok(): glGetError() == GL_NO_ERROR, keeping the first error's value for gl_line().
  bool gl_ok();
  // The outermost of bind(), invalidate() and sync() running, for gl_line()'s site.
  struct Entry {
    Entry(Targets& t, const char* site);
    ~Entry();
    Entry(const Entry&) = delete;
    Entry& operator=(const Entry&) = delete;
    Targets& t_;
    bool outer_;
  };
  const char* site_ = nullptr;       // the outermost entry running
  const char* fail_site_ = nullptr;  // the one that ended with gl_failure() set
  uint32_t gl_error_ = 0;
  const char* gl_failure_ = nullptr;
  const char* stop_case_ = nullptr;
  const char* asker_ = nullptr;     // asked_by()
  const char* who_ = "?";           // who asked for the write-backs running
  const char* declined_ = "";       // declined()
  // Why no held colour buffer at `src` serves as a source `width` pixels wide with `rows` rows.
  const char* source_refusal(uint32_t src, uint32_t width, uint32_t rows) const;
  bool decline(const char* why) {
    declined_ = why;
    return true;
  }
  char stop_line_[96] = {};
  bool depth_model();
  bool check(uint32_t first, uint32_t count, uint32_t step);
  int depth_model_ = -1;  // the pass's depth conversion (targets.cpp), -1 until chosen
  char check_line_[448] = {};
  // resample(): colour, depth, one stencil bit; the conversion chosen (-1 not yet, -2 none).
  uint32_t resample_program_[3] = {};
  int resample_model_ = -1;
  // The passes' programs and vertex array, made once (false with gl_failure() when they cannot).
  bool passes();
  // The depth/stencil read-back's pass: its two programs (depth, stencil), a vertex array with no
  // attributes, and kPacks RGBA8 textures on framebuffer objects, each kept at its size, so that
  // buffers of two sizes that alternate do not reallocate one each time; a new size takes them in
  // turn (pack_next_).
  static constexpr int kPacks = 3;
  uint32_t pack_program_[2] = {}, pack_vao_ = 0, pack_texture_[kPacks] = {}, pack_fbo_[kPacks] = {};
  uint32_t down_program_ = 0;  // the reduction of a scaled colour buffer to 1x (read_colour)
  uint32_t pack_width_[kPacks] = {}, pack_height_[kPacks] = {}, pack_next_ = 0;
  // The transfer's programs, the source textures of its 2x2 downscale from copies (one for each
  // input address and size), and the screens' own textures (screen_texture()).
  uint32_t transfer_program_ = 0, transfer_copy_program_ = 0, transfer_down2_program_ = 0;
  uint32_t screen_[2] = {};
  static constexpr int kSources = 4;
  Source source_[kSources];
  uint64_t sources_ = 0;  // uses of source_
  // Recent uniform MEMORY writes. These describe the bytes in VRAM even when GL owes
  // newer pixels. A write-back invalidates them like any other write to memory.
  struct Fill {
    uint32_t addr, size;
  };
  Fill fills_[kSurfaces] = {};
  uint32_t next_fill_ = 0;
  uint8_t* vram_;
  uint8_t* fcram_;
  Set set_[kSets];
  Surface surf_[kSurfaces];
  uint32_t read_fbo_ = 0;  // write_back()'s framebuffer object for a colour buffer's glReadPixels
  int current_ = -1;  // the pair bound last, -1 none
  uint64_t binds_ = 0, transfers_ = 0, pairs_ = 0;
  Output output_[kOutputs];
  Copy copy_[kCopies];
  uint64_t copies_ = 0;
  uint64_t contents_ = 0;  // Surface::content
  Watcher* watcher_ = nullptr;
  void (*before_)(void*) = nullptr;  // before_gl()
  void* before_ctx_ = nullptr;
  void held() const {
    if (before_ != nullptr) before_(before_ctx_);
  }
  uint32_t restores_ = 0;  // state_restores()
};

}  // namespace targets
