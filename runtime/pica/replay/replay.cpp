// The replay of a capture recording (replay.h): PICACAP/PICAIDX version 1, frame records "FRAM".
// This is the second reader after tests/capture-check.py and refuses what the format does not
// allow. What the replay does with each record:
//   MEMORY  copied, where it stands in the recording, into its own image of VRAM or the linear
//           heap, which start as zeros; anywhere else stops by name. No assumption about which
//           event wrote it. The GPU's own writes land in the same image: flushed GL targets,
//           DisplayTransfer. Every reader and writer of either memory here calls Targets::sync()
//           first (of the linear heap too, where a transfer's output may be held in GL), and the
//           replay's end calls Targets::finish(), so that what a flush or a transfer in GL left
//           reaches memory in time; every writer of either memory tells the pipeline's texture
//           cache (Pipeline::written), and the targets tell it of their own writes.
//   FILL    a VRAM MemoryFill with a single word in place of its full MEMORY payload.
//   LIST    fed to runtime/pica as one command list (pica::Gpu::submit_list), in order; its
//           FRAMEBUFFER_FLUSH and _INVALIDATE act on the GL targets (targets.h), which hold the
//           colour and depth buffers between VRAM and GL, and its draws go to the pipeline
//           (pipeline.h), in the headless GL context the replay opens first.
//   GX      RequestDMA and FlushCacheRegions have done their work through the MEMORY records that
//           follow them, ProcessCommandList through its LIST; each must be followed by those
//           records, in order, before the next GX or FBINFO record (other MEMORY records may come
//           between them). DisplayTransfer is done here, from our image to our image
//           (runtime/pica/transfer.h), or in GL from a held colour buffer or, with the 2x2
//           downscale, from held copies (Targets::transfer), and is followed by its FBINFO. TextureCopy (GX 4) is done here on the CPU from our
//           image to our image (pica::texture_copy), after both ranges are synced, and is
//           followed by its FBINFO too. Every other GX command, and a transfer of another kind,
//           has no implementation yet and stops by name.
//   FBINFO  the one a DisplayTransfer causes loads the screens whose flag is set (load_screens);
//           the others, at a frame's end, are what the game wrote and change nothing.
//   FBLOAD  GSP's load at a VBlank pair: loads the screens whose flag is set (load_screens).
#include "replay.h"

#include <GLES3/gl32.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../../shared/fill_record.h"
#include "egl.h"
#include "pica.h"
#include "once_run.h"
#include "pipeline.h"
#include "png.h"
#include "record_ahead.h"
#include "profile.h"
#include "targets.h"
#include "transfer.h"

namespace {

// The capture format: the headers, the frame record and the record types.
constexpr uint32_t kVersion = 1, kFrameMagic = 0x4D415246;  // "FRAM"
constexpr uint32_t kGx = 1, kList = 2, kMemory = 3, kFbInfo = 4, kFbLoad = 5;
constexpr uint32_t kFbInfoBytes = 0x80;
// VRAM at 0x1F000000, 0x600000 bytes (3dbrew "Memory layout",
// https://www.3dbrew.org/wiki/Memory_layout, listed in docs/reference/SOURCES.md); the linear
// heap from 0x30000000, 0x08000000 bytes (docs/titles/msr.md section 4: this title's kernel
// release 0x0234 maps LINEAR at 0x30000000).
constexpr uint32_t kVramBase = 0x1F000000, kVramSize = 0x00600000;
constexpr uint32_t kLinearBase = 0x30000000, kLinearSize = 0x08000000;
// GSP Shared Memory (3dbrew, https://www.3dbrew.org/wiki/GSP_Shared_Memory), "Commands": the GX
// command ids 0-5.
const char* const kGxNames[] = {"RequestDMA",      "ProcessCommandList", "MemoryFill",
                                "DisplayTransfer", "TextureCopy",        "FlushCacheRegions"};

// The FAIL or STOP line. The longest the code makes is a GL failure's text, which a Targets
// (targets.h) holds in 448 bytes at most, with its prefix and frame number; or a path the caller
// gave, which is at most PATH_MAX (4096) with its reason; none is cut at this size.
char g_line[8192];

__attribute__((format(printf, 1, 2))) bool bad(const char* format, ...) {
  va_list args;
  va_start(args, format);
  vsnprintf(g_line, sizeof g_line, format, args);
  va_end(args);
  return false;
}

uint32_t u32(const uint8_t* p) {
  uint32_t v;
  memcpy(&v, p, 4);
  return v;
}

// A record that the last GX command causes and that must come next.
struct Expected {
  uint32_t type, addr, size;
  uint32_t word = 0;  // GX MemoryFill
};

struct State {
  uint8_t* vram = nullptr;
  uint8_t* linear = nullptr;
  pica::Gpu gpu;
  targets::Targets* targets = nullptr;
  pipeline::Pipeline* pipeline = nullptr;
  Expected expected[3];
  int expect_next = 0, expect_end = 0;
  uint32_t gx = 0;  // the GX command whose records are expected
  // Each screen's framebuffer in our memory as GSP last loaded it (top, bottom), or nullptr,
  // and its address (as the framebuffer info gives it).
  const uint8_t* screen[2] = {nullptr, nullptr};
  uint32_t screen_addr[2] = {0, 0};
  // The events that can change what the screens show (session_screen_changes()).
  uint32_t screen_changes = 0;
  // Per screen (top, bottom): the events that can change what that screen shows
  // (session_screen_changes_of()).
  uint32_t screen_changes_of[2] = {0, 0};
  uint32_t k = 0;  // the frame being replayed (one_frame)
  once::Run once;  // draws of a second buffer of equal content left out (once_run.h, #262)
  // The player's mode (session_leave_out_draws, leave_out_draw()): the draws left out, and the
  // first STOP line of each kind (the line without " frame <n>"), at most kKinds kinds; draws
  // of a kind beyond them are left out and counted only.
  static constexpr uint32_t kKinds = 32, kKindBytes = 320;
  uint64_t left_out = 0;
  uint32_t kinds = 0;
  char kind[kKinds][kKindBytes] = {};
  uint32_t kind_len[kKinds] = {};
  // The test hook (session_force_draw_stop): the renderer of the frames from force_from to the
  // first draw, which it refuses (forced is then its case); nullptr when none is due.
  pica::Renderer* force = nullptr;
  uint32_t force_from = 0;
  bool force_done = false;
  const char* forced = nullptr;
  // session_poll().
  void (*poll)(void*) = nullptr;
  void* poll_ctx = nullptr;
};

// The STOP line of `st` (a register's or the vertex shader's) as the replay ends with it: the
// register's line (pica::format_stop), or in its place the case the targets, the pipeline or the
// test hook named. One place for both the hard stop (act()) and the line of a draw left out
// (leave_out_draw()), so that the two cannot differ.
void stop_line(const State& s, const pica::Status& st, uint32_t k, char* buf, size_t size) {
  pica::format_stop(st, buf, size);
  // A draw's reader or an INVALIDATE that met a buffer drawn into after a FLUSH: the case, not
  // the register the handler stopped at.
  if (s.targets->stop_case() != nullptr)
    snprintf(buf, size, "pica: STOP %s frame %u", s.targets->stop_case(), k);
  // A draw stopped for one of the pipeline's cases (Pipeline::stop_case): the case.
  if (st.stop == pica::Stop::kRegister && s.pipeline->stop_case() != nullptr)
    snprintf(buf, size, "pica: STOP %s frame %u", s.pipeline->stop_case(), k);
  if (st.stop == pica::Stop::kRegister && s.forced != nullptr)
    snprintf(buf, size, "pica: STOP %s frame %u", s.forced, k);
}

// The player's mode's answer to pica::Renderer::left_out (pipeline.h, leave_out). A draw that
// would stop is left out, its STOP line kept once per kind; true. False - the replay stops as
// before - for a stop that names FRAMEBUFFER_INVALIDATE or _FLUSH (0x110, 0x111) or that comes
// with a GL failure: draw() names 0x111 for GL's failures and for a write-back it could not make
// (pipeline.h), ours and not the game's, after which GL's state is not known. A draw left out
// changes the picture only, never what the game does: the boundary carries frames one way
// (runtime/shared/boundary.h), so the guest never reads the replay's memory or GL.
bool leave_out_draw(void* ctx, const pica::Gpu&, uint32_t stop) {
  State& s = *static_cast<State*>(ctx);
  if (stop == 0x110 || stop == 0x111 || s.targets->gl_failure() != nullptr) return false;
  pica::Status st;
  st.stop = stop >= pica::kVertexShader ? pica::Stop::kVertexShader : pica::Stop::kRegister;
  st.id = stop;
  st.frame = s.k;
  char line[State::kKindBytes];
  stop_line(s, st, s.k, line, sizeof line);
  s.pipeline->forget_stop_case();
  s.targets->forget_stop_case();
  s.forced = nullptr;
  ++s.left_out;
  // The kind: the line up to its last " frame " (every STOP line ends with " frame <n>").
  size_t len = strlen(line);
  for (const char* f = strstr(line, " frame "); f != nullptr; f = strstr(f + 1, " frame "))
    len = size_t(f - line);
  for (uint32_t i = 0; i < s.kinds; ++i)
    if (s.kind_len[i] == len && memcmp(s.kind[i], line, len) == 0) return true;
  if (s.kinds < State::kKinds) {
    memcpy(s.kind[s.kinds], line, sizeof line);
    s.kind_len[s.kinds++] = uint32_t(len);
  }
  return true;
}

// The test hook (session_force_draw_stop): the pipeline's renderer, but the first draw it is
// given stops naming GPUREG_DRAWELEMENTS with the hook's case, as a draw the renderer has no
// implementation for: left out in the player's mode, ending the replay otherwise.
class Forced final : public pica::Renderer {
 public:
  explicit Forced(State& s) : s_(s) {}
  bool flush(const pica::Gpu& gpu, uint32_t* stop) override { return s_.pipeline->flush(gpu, stop); }
  bool invalidate(const pica::Gpu& gpu, uint32_t* stop) override {
    return s_.pipeline->invalidate(gpu, stop);
  }
  bool draw(const pica::Gpu& gpu, const pica::Draw& d, uint32_t* stop) override {
    if (s_.force_done) return s_.pipeline->draw(gpu, d, stop);
    s_.force_done = true;
    s_.forced = "DRAWELEMENTS (0x22F) forced by the test hook pica_stop_frame";
    *stop = 0x22F;
    return false;
  }
  bool left_out(const pica::Gpu& gpu, uint32_t stop) override {
    return s_.pipeline->left_out(gpu, stop);
  }

 private:
  State& s_;
};

// The screens' framebuffers: rows of 240 RGB8 pixels (the framebuffer info's stride, 0x2D0
// bytes), 400 rows on the top screen and 320 on the bottom ("800x240, with only 400 usable pixels
// per eye per line", "320x240", https://www.3dbrew.org/wiki/Hardware). A row is a column of the
// panel as the 3DS is held: "If the 3DS is held normally, the first pixel is in the bottom-left
// corner" (https://www.3dbrew.org/wiki/GPU/External_Registers, "LCD Source Framebuffer Setup";
// the rows are the panel's 240-pixel lines, which run up from there, and the next row is the
// next column to the right). Images are written as the screen shows them (write_screens).
constexpr uint32_t kRowPixels = 240, kRows[2] = {400, 320};
const char* const kScreen[2] = {"top", "bottom"};

// The frame record at `frame` (its header included, `size` bytes): every record's type and size
// as the capture format allows them, the count in the header, and an FBINFO last.
bool check_frame(const uint8_t* frame, uint32_t size, uint32_t k) {
  if (size < 16 || u32(frame) != kFrameMagic || u32(frame + 4) != k || u32(frame + 8) != size)
    return bad("frame %u: the frame header is not \"FRAM\", %u, %u bytes", k, k, size);
  uint32_t count = 0, last = 0;
  for (uint32_t p = 16; p < size; ++count) {
    const uint32_t left = size - p;
    const uint32_t type = left >= 8 ? u32(frame + p) : 0, rsize = left >= 8 ? u32(frame + p + 4) : 0;
    if (left < 8 || rsize < 8 || rsize % 4 != 0 || rsize > left)
      return bad("frame %u record %u: size %u", k, count, rsize);
    if (type == kGx && rsize != 40) return bad("frame %u record %u: GX of %u bytes", k, count, rsize);
    if (type == kList || type == kMemory) {
      const uint64_t n = rsize >= 16 ? u32(frame + p + 12) : 0, pad = (4 - n % 4) % 4;
      if (rsize < 16 || rsize != 16 + n + pad || (type == kList && (n == 0 || n % 8 != 0)))
        return bad("frame %u record %u: %s of %u bytes holds %u bytes", k, count,
                   type == kList ? "LIST" : "MEMORY", rsize, uint32_t(n));
      for (uint64_t i = 16 + n; i < rsize; ++i)
        if (frame[p + i] != 0) return bad("frame %u record %u: padding is not zero", k, count);
    }
    if ((type == kFbInfo || type == kFbLoad) && rsize != 8 + kFbInfoBytes)
      return bad("frame %u record %u: %s of %u bytes", k, count,
                 type == kFbInfo ? "FBINFO" : "FBLOAD", rsize);
    if (type == fill_record::kType) {
      if (rsize != fill_record::kBytes)
        return bad("frame %u record %u: FILL of %u bytes", k, count, rsize);
      const uint32_t addr = u32(frame + p + 8), n = u32(frame + p + 12);
      if (n == 0 || ((addr | n) & 7) != 0 || addr < kVramBase ||
          uint64_t(addr) + n > kVramBase + kVramSize)
        return bad("frame %u record %u: invalid FILL range", k, count);
    } else if (type < kGx || type > kFbLoad) {
      return bad("frame %u record %u: unknown type %u", k, count, type);
    }
    last = type;
    p += rsize;
  }
  if (count != u32(frame + 12))
    return bad("frame %u: the header says %u records, it holds %u", k, u32(frame + 12), count);
  if (last != kFbInfo) return bad("frame %u: does not end with an FBINFO record", k);
  return true;
}

// The record's place in our memory image, or nullptr (VRAM and the linear heap only).
uint8_t* place(State& s, uint32_t addr, uint32_t size) {
  if (addr >= kVramBase && addr - kVramBase <= kVramSize && size <= kVramSize - (addr - kVramBase))
    return s.vram + (addr - kVramBase);
  if (addr >= kLinearBase && addr - kLinearBase <= kLinearSize &&
      size <= kLinearSize - (addr - kLinearBase))
    return s.linear + (addr - kLinearBase);
  return nullptr;
}

// The address a GX command names for physical `phys`; `given` when it is `given`'s own.
uint32_t named(uint32_t phys, uint32_t given);

// The physical address of `addr` in VRAM or the linear heap (place() found it there): VRAM from
// pica::kVramPhysical, the linear heap from the start of FCRAM
// (https://www.3dbrew.org/wiki/Memory_layout, listed in docs/reference/SOURCES.md).
uint32_t physical(uint32_t addr) {
  if (addr >= kVramBase && addr - kVramBase < kVramSize)
    return addr - kVramBase + pica::kVramPhysical;
  return addr - kLinearBase + pipeline::Pipeline::kFcramPhysical;
}

uint32_t named(uint32_t phys, uint32_t given) {
  if (phys == physical(given)) return given;
  if (phys >= pica::kVramPhysical && phys - pica::kVramPhysical < kVramSize)
    return phys - pica::kVramPhysical + kVramBase;
  return phys - pipeline::Pipeline::kFcramPhysical + kLinearBase;
}

// Before a reader (`write` false) or a writer of `size` bytes at `addr` (place() found them): the
// GL targets write back what they owe memory there (Targets::sync), a flush's buffers in VRAM or
// a transfer's output in either. False when the targets cannot (a write over draws not flushed).
bool sync(State& s, uint32_t addr, uint32_t size, bool write, const char* who) {
  s.targets->asked_by(who);
  return s.targets->sync(physical(addr), size, write);
}

// Bytes [addr, addr + size) written (a MEMORY record, a DisplayTransfer's output): each loaded
// screen whose framebuffer they overlap may show another picture (session_screen_changes_of).
void screen_written(State& s, uint32_t addr, uint32_t size) {
  for (int i = 0; i < 2; ++i)
    if (s.screen[i] != nullptr && addr < s.screen_addr[i] + kRowPixels * 3 * kRows[i] &&
        s.screen_addr[i] < addr + size)
      ++s.screen_changes_of[i];
}

// The FBINFO a DisplayTransfer causes and an FBLOAD (GSP's load at a VBlank pair, capture.cpp):
// GSP "loads this framebuffer info entry data into GSP state once the GPU finishes processing GX
// commands 3 or 4" when the header's flag (byte 1 bit 0) is set; the guest loads it at VBlank, as
// Azahar does (runtime/hle/ipc_gsp.cpp, gsp_vblank). Each screen whose flag is set is loaded. The
// entry is the one header byte 0 names ("it sets index to (index+1) & 1. Then it writes the
// framebuffer info entry"), 0x1C bytes from +4: word 1 the left framebuffer, 2 the right, 3 the
// stride, 4 the format (https://www.3dbrew.org/wiki/GSP_Shared_Memory; format bits:
// https://www.3dbrew.org/wiki/GPU/External_Registers, "Framebuffer format"). Implemented:
// format RGB8 (bits 0-2 = 1), interlacing A, or AB (bits 5-4 = 2) on the top screen with a right
// framebuffer (the replay shows the left one); DMA size 0-2, or 3 (bits 8-9) when every
// framebuffer the screen uses is in VRAM (the page: "FCRAM doesn't support DMA size 3 ... and will
// show a black screen instead"); no other bit; stride 0x2D0. Anything else stops, and so does an
// index above 1. A screen whose flag is clear keeps what it shows.
// ASSUMPTION: a 2D screen shows the left eye of an AB (3D) top screen; flips if Azahar with the
// 3D slider at 0 shows a picture that differs from the left framebuffer.
// ASSUMPTION: a DisplayTransfer with a screen's flag clear changes nothing on that screen; 3dbrew
// says GSP then "toggles the active framebuffer register", but Azahar runs this game with loads
// at VBlank only (the flag set by the game after its DisplayTransfer is cleared at the next VBlank
// with no GX command finishing in between); flips if a screen's picture differs from Azahar's.
// *loaded: whether a screen was loaded.
bool load_screens(State& s, const uint8_t* info, uint32_t k, bool* loaded) {
  *loaded = false;
  for (int i = 0; i < 2; ++i) {
    const uint8_t* b = info + 0x40 * i;
    if ((b[1] & 1) == 0) continue;
    if (b[0] > 1) return bad("pica: STOP FBINFO %s header 0x%08X frame %u", kScreen[i], u32(b), k);
    *loaded = true;
    const uint8_t* e = b + 4 + 0x1C * b[0];
    const uint32_t left = u32(e + 4), right = u32(e + 8), stride = u32(e + 12), format = u32(e + 16);
    const uint32_t mode = format >> 4 & 3, dma = format >> 8 & 3;
    if ((format & ~0x337u) != 0 || (format & 7) != 1 ||
        !(mode == 0 || (i == 0 && mode == 2)))
      return bad("pica: STOP FBINFO %s format 0x%08X frame %u", kScreen[i], format, k);
    if (stride != kRowPixels * 3)
      return bad("pica: STOP FBINFO %s stride 0x%X frame %u", kScreen[i], stride, k);
    const uint32_t bytes = stride * kRows[i];
    const auto in_vram = [&](uint32_t addr) {
      return addr >= kVramBase && addr - kVramBase <= kVramSize &&
             bytes <= kVramSize - (addr - kVramBase);
    };
    if (dma == 3 && (!in_vram(left) || (i == 0 && mode == 2 && !in_vram(right))))
      return bad("pica: STOP FBINFO %s format 0x%08X frame %u", kScreen[i], format, k);
    // A screen shown from another framebuffer (or for the first time) may show another picture.
    if (s.screen[i] == nullptr || s.screen_addr[i] != left) ++s.screen_changes_of[i];
    s.screen[i] = place(s, left, bytes);
    s.screen_addr[i] = left;
    if (s.screen[i] == nullptr)
      return bad("pica: STOP FBINFO %s 0x%08X outside VRAM and the linear heap frame %u",
                 kScreen[i], left, k);
  }
  return true;
}

// One record. Returns false with g_line set: *stop tells a STOP line from a FAIL.
bool act(State& s, const uint8_t* r, uint32_t k, uint32_t index, bool* stop) {
  const uint32_t type = u32(r), addr = u32(r + 8), size = u32(r + 12);
  const bool expecting = s.expect_next < s.expect_end;
  const Expected* want = expecting ? &s.expected[s.expect_next] : nullptr;
  const char* gx = s.gx < 6 ? kGxNames[s.gx] : "";
  if (type == kGx || type == kFbInfo || type == kFbLoad) {
    if (type == kFbInfo && want != nullptr && want->type == kFbInfo) {
      ++s.expect_next;
      *stop = true;
      bool loaded = false;
      if (!load_screens(s, r + 8, k, &loaded)) return false;
      ++s.screen_changes;  // a DisplayTransfer's output, now on the screens
      *stop = false;
      return true;
    }
    if (expecting)
      return bad("frame %u record %u: GX %s is not followed by the records it causes", k, index, gx);
    if (type == kFbInfo) return true;
    if (type == kFbLoad) {
      *stop = true;
      bool loaded = false;
      if (!load_screens(s, r + 8, k, &loaded)) return false;
      if (loaded) ++s.screen_changes;  // another framebuffer may be shown now
      *stop = false;
      return true;
    }
    if (type == kGx && !s.once.event()) return bad("GL: frame %u: draw-once: %s", k, s.once.failure());
    uint32_t w[8];
    memcpy(w, r + 8, sizeof w);
    s.gx = w[0] & 0xFF;
    // A copy or transfer of a buffer that was not drawn is taken from the one that holds its
    // content (once.h).
    if (s.gx == 3 || s.gx == 4) w[1] = named(s.once.source(physical(w[1])), w[1]);
    s.expect_next = s.expect_end = 0;
    *stop = true;
    if (s.gx == 0) {  // RequestDMA: word 2 the destination, word 3 the size
      s.expected[s.expect_end++] = {kMemory, w[2], w[3]};
    } else if (s.gx == 1) {  // ProcessCommandList: word 1 the address, 2 the size, 3 gas update
      if (w[3] != 0) return bad("pica: STOP GX ProcessCommandList gas update frame %u", k);
      s.expected[s.expect_end++] = {kList, w[1], w[2]};
    } else if (s.gx == 5) {  // FlushCacheRegions: three (address, size), up to the first size 0
      for (int b = 0; b < 3 && w[2 + 2 * b] != 0; ++b)
        s.expected[s.expect_end++] = {kMemory, w[1 + 2 * b], w[2 + 2 * b]};
    } else if (s.gx == 3) {  // DisplayTransfer: word 1 the source, 2 the destination
      const pica::Transfer t = {w[3] & 0xFFFF, w[3] >> 16, w[4] & 0xFFFF, w[4] >> 16, w[5]};
      uint32_t in_bytes, out_bytes;
      if (!pica::transfer_sizes(t, &in_bytes, &out_bytes))
        return bad("pica: STOP GX DisplayTransfer %ux%u to %ux%u flags 0x%08X frame %u", t.in_w,
                   t.in_h, t.out_w, t.out_h, t.flags, k);
      const uint8_t* from = place(s, w[1], in_bytes);
      uint8_t* to = place(s, w[2], out_bytes);
      if (from == nullptr || to == nullptr || (from < to + out_bytes && to < from + in_bytes))
        return bad("pica: STOP GX DisplayTransfer 0x%08X+0x%X to 0x%08X+0x%X frame %u", w[1],
                   in_bytes, w[2], out_bytes, k);
      // In GL when the source is a held colour buffer, or held TextureCopy copies for the 2x2
      // downscale: nothing is read back.
      bool in_gl = false;
      if (!s.targets->transfer(t, physical(w[1]), in_bytes, physical(w[2]), out_bytes, &in_gl) ||
          (!in_gl && (!sync(s, w[1], in_bytes, false, "CPU DisplayTransfer source") ||
                      !sync(s, w[2], out_bytes, true, "CPU DisplayTransfer destination")))) {
        if (s.targets->gl_failure() != nullptr) {  // ours, not the game's: a FAIL
          *stop = false;
          return bad("GL: frame %u GX DisplayTransfer: %s", k, s.targets->gl_failure());
        }
        if (s.targets->stop_case() != nullptr)  // its source drawn into after a FLUSH
          return bad("pica: STOP GX DisplayTransfer %s frame %u", s.targets->stop_case(), k);
        return bad("pica: STOP GX DisplayTransfer into render targets not flushed frame %u", k);
      }
      if (!in_gl) {
        profile::record(profile::kCpuTransfers, "DisplayTransfer %ux%u to %ux%u flags 0x%08X: %s",
                        t.in_w, t.in_h, t.out_w, t.out_h, t.flags, s.targets->declined());
        profile::Scope transfer(profile::kTransfer);
        pica::display_transfer(t, from, to);
      }
      s.pipeline->written(physical(w[2]), out_bytes);
      screen_written(s, w[2], out_bytes);  // its output into a framebuffer a screen shows
      s.expected[s.expect_end++] = {kFbInfo, 0, 0};
    } else if (s.gx == 4) {  // TextureCopy: word 1 the source, 2 the destination (transfer.h)
      const pica::TextureCopy c = {w[3], w[4], w[5], w[6]};
      uint32_t in_bytes, out_bytes;
      if (!pica::texture_copy_sizes(c, &in_bytes, &out_bytes))
        return bad("pica: STOP GX TextureCopy size 0x%X in 0x%08X out 0x%08X flags 0x%08X frame %u",
                   c.size, c.in_dim, c.out_dim, c.flags, k);
      const uint8_t* from = place(s, w[1], in_bytes);
      uint8_t* to = place(s, w[2], out_bytes);
      if (from == nullptr || to == nullptr || (from < to + out_bytes && to < from + in_bytes))
        return bad("pica: STOP GX TextureCopy 0x%08X+0x%X to 0x%08X+0x%X frame %u", w[1], in_bytes,
                   w[2], out_bytes, k);
      // It copies bytes as they are, alpha included: a source that holds a colour buffer whose
      // alpha was left unknown stops (Pipeline::alpha_unknown).
      if (s.pipeline->alpha_unknown(physical(w[1]), in_bytes))
        return bad("pica: STOP GX TextureCopy read of 0x%08X+0x%X in a colour buffer of unknown "
                   "alpha frame %u", physical(w[1]), in_bytes, k);
      // In GL when the source is a held colour buffer taken whole as rows of tiles
      // (Targets::texture_copy): nothing is read back, and the texture that samples the
      // destination takes the copy in GL. Otherwise on the CPU, from our image to our image: a
      // held colour buffer it reads is written back first (at 1x when it is held at a scale), as
      // for any reader of memory.
      bool in_gl = false;
      if (!s.targets->texture_copy(c, physical(w[1]), in_bytes, physical(w[2]), out_bytes,
                                   &in_gl) ||
          (!in_gl && (!sync(s, w[1], in_bytes, false, "CPU TextureCopy source") ||
                      !sync(s, w[2], out_bytes, true, "CPU TextureCopy destination")))) {
        if (s.targets->gl_failure() != nullptr) {  // ours, not the game's: a FAIL
          *stop = false;
          return bad("GL: frame %u GX TextureCopy: %s", k, s.targets->gl_failure());
        }
        if (s.targets->stop_case() != nullptr)
          return bad("pica: STOP GX TextureCopy %s frame %u", s.targets->stop_case(), k);
        return bad("pica: STOP GX TextureCopy into render targets not flushed frame %u", k);
      }
      if (!in_gl) {
        profile::record(profile::kCpuTransfers, "TextureCopy 0x%X in 0x%08X out 0x%08X: %s", c.size,
                        c.in_dim, c.out_dim, s.targets->declined());
        {
          profile::Scope transfer(profile::kTransfer);
          pica::texture_copy(c, from, to);
        }
        s.pipeline->written(physical(w[2]), out_bytes);
      }
      screen_written(s, w[2], out_bytes);
      // GSP loads the framebuffer info "once the GPU finishes processing GX commands 3 or 4".
      s.expected[s.expect_end++] = {kFbInfo, 0, 0};
    } else if (s.gx == 2) {  // MemoryFill: words 1-3 buffer 0 start, value, end; 4-6 buffer 1
      // 3dbrew "GSP Shared Memory", MemoryFill (listed in docs/reference/SOURCES.md): "If the
      // start address for a buffer is 0, that buffer is skipped". The guest fills the buffers and
      // records each one's bytes (runtime/hle/ipc_gsp.cpp, gx_memory_fill), so the fill is the
      // MEMORY records announced here. A compact FILL must match the announced word too.
      for (int b = 0; b < 2; ++b) {
        const uint32_t start = w[1 + 3 * b], end = w[3 + 3 * b];
        if (start == 0) continue;
        if (end <= start)
          return bad("pica: STOP GX MemoryFill buffer %d 0x%08X to 0x%08X frame %u", b, start, end, k);
        s.expected[s.expect_end++] = {kMemory, start, end - start, w[2 + 3 * b]};
      }
    } else {
      return bad("pica: STOP GX 0x%02X frame %u", s.gx, k);
    }
    *stop = false;
    return true;
  }
  // Every MEMORY record is applied where it stands, in recording order, whatever caused it: the
  // next one the last GX command announced is checked off, any other is memory the GPU sees from
  // now on (bytes of the linear heap that changed, recorded before the GX command that reads them
  // or at the end of a frame with a flush; anything else the recorder may add).
  // A LIST must be the one ProcessCommandList announced; only MEMORY records may come before it.
  const bool fill = type == fill_record::kType;
  const bool matches = want != nullptr && want->type == (fill ? kMemory : type) &&
                       want->addr == addr && want->size == size;
  if (fill && (!matches || s.gx != 2 || want->word != u32(r + 16)))
    return bad("frame %u record %u: FILL does not match GX MemoryFill", k, index);
  if (matches) ++s.expect_next;
  if (type == kList) {
    if (want == nullptr)
      return bad("frame %u record %u: a LIST that no ProcessCommandList announced", k, index);
    if (!matches)
      return bad("frame %u record %u: LIST 0x%08X+0x%X, but GX %s names %s 0x%08X+0x%X", k, index,
                 addr, size, gx, want->type == kList ? "LIST" : "MEMORY", want->addr, want->size);
    const pica::Status& st =
        s.gpu.submit_list(reinterpret_cast<const uint32_t*>(r + 16), size / 4);
    if (st.stop == pica::Stop::kNone) return true;
    *stop = true;
    // A GL failure in bind(), invalidate() or sync() is ours, not the game's: the FAIL line names
    // the call and GL's error, where the register they stop at would blame the game.
    if (st.stop == pica::Stop::kRegister && (st.id == 0x110 || st.id == 0x111) &&
        s.targets->gl_line(g_line, sizeof g_line, k)) {
      *stop = false;
      return false;
    }
    stop_line(s, st, k, g_line, sizeof g_line);
    return false;
  }
  if (!s.once.event()) return bad("GL: frame %u: draw-once: %s", k, s.once.failure());
  if (place(s, addr, size) == nullptr) {
    *stop = true;
    return bad("pica: STOP MEMORY 0x%08X+0x%X outside VRAM and the linear heap frame %u", addr,
               size, k);
  }
  s.targets->asked_by("memory record");
  // Consume the planner entry even for a FILL. Its word is known without a plan too.
  const int one_word = s.once.one_word();
  if (!s.targets->write_record(physical(addr), size, r + 16, fill ? 1 : one_word)) {
    *stop = s.targets->gl_failure() == nullptr;
    if (!*stop)
      return bad("GL: frame %u MEMORY 0x%08X+0x%X: %s", k, addr, size, s.targets->gl_failure());
    return bad("pica: STOP MEMORY 0x%08X+0x%X into render targets not flushed frame %u", addr,
               size, k);
  }
  s.pipeline->written(physical(addr), size);
  for (int i = 0; i < 2; ++i)  // bytes written into a screen's framebuffer
    if (s.screen[i] != nullptr && addr < s.screen_addr[i] + kRowPixels * 3 * kRows[i] &&
        s.screen_addr[i] < addr + size)
      ++s.screen_changes;
  screen_written(s, addr, size);
  return true;
}

}  // namespace

// The screen as the 3DS held normally shows it (replay.h): image pixel (x, y) (y from the top)
// is the framebuffer's row x, pixel 239 - y; its bytes B, G, R become R, G, B and an opaque A.
void screen_shown(const uint8_t* framebuffer, uint32_t rows, uint8_t* rgba) {
  for (uint32_t y = 0; y < kRowPixels; ++y)
    for (uint32_t x = 0; x < rows; ++x) {
      const uint8_t* q = framebuffer + 3 * (size_t(x) * kRowPixels + (kRowPixels - 1 - y));
      uint8_t* o = rgba + 4 * (size_t(y) * rows + x);
      o[0] = q[2], o[1] = q[1], o[2] = q[0], o[3] = 255;
    }
}

namespace {

// targets::native_screens: screen i as the app presents it, from its GL texture
// (Targets::screen_texture) at the panel's size, turned as screen_shown() turns a framebuffer:
// image pixel (x, y) is texel (gw - 1 - y, x); gh x gw pixels (640x384, 640x480).
bool native_screen(State& s, int i, png::Image* image) {
  uint32_t gw = 0, gh = 0;
  const uint32_t texture =
      s.targets->screen_texture(physical(s.screen_addr[i]), kRows[i], i, &gw, &gh);
  if (texture == 0) return false;
  uint8_t* texels = static_cast<uint8_t*>(malloc(size_t(gw) * gh * 4));
  image->rgba = static_cast<uint8_t*>(malloc(size_t(gw) * gh * 4));
  if (texels == nullptr || image->rgba == nullptr) {
    free(texels);
    return false;
  }
  GLuint fbo = 0;
  GLint read = 0;
  glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
  glPixelStorei(GL_PACK_ALIGNMENT, 4);
  glReadPixels(0, 0, GLsizei(gw), GLsizei(gh), GL_RGBA, GL_UNSIGNED_BYTE, texels);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, GLuint(read));
  glDeleteFramebuffers(1, &fbo);
  const bool ok = glGetError() == GL_NO_ERROR;
  image->width = gh, image->height = gw;
  for (uint32_t y = 0; ok && y < gw; ++y)
    for (uint32_t x = 0; x < gh; ++x) {
      const uint8_t* q = texels + 4 * (size_t(x) * gw + (gw - 1 - y));
      uint8_t* o = image->rgba + 4 * (size_t(y) * gh + x);
      o[0] = q[0], o[1] = q[1], o[2] = q[2], o[3] = 255;
    }
  free(texels);
  return ok;
}

// The two screens at the end of frame k (replay.h, Shot), turned by screen_shown(): rows x 240
// pixels (400x240 top, 320x240 bottom), from memory after a sync (a transfer's output held in GL
// is written there first). The app presents the same images from GL. With targets::native_screens
// on, the GL textures at the panels' size instead (native_screen()).
bool write_screens(State& s, const Shot& shot, uint32_t k) {
  for (int i = 0; i < 2; ++i) {
    if (s.screen[i] == nullptr)
      return bad("frame %u: no DisplayTransfer has loaded the %s screen", k, kScreen[i]);
    if (targets::native_screens) {
      png::Image image;
      if (!native_screen(s, i, &image)) {
        png::release(&image);
        if (s.targets->stop_case() != nullptr)
          return bad("pica: STOP %s screen %s frame %u", kScreen[i], s.targets->stop_case(), k);
        return bad("GL: frame %u %s screen at native size: %s", k, kScreen[i],
                   s.targets->gl_failure() != nullptr ? s.targets->gl_failure() : "?");
      }
      const char* why;
      const uint32_t w = image.width, h = image.height;
      const bool ok = png::write(shot.path[i], image, &why);
      png::release(&image);
      if (!ok) return bad("%s: %s", shot.path[i], why);
      printf("pica-replay: wrote %s %ux%u\n", shot.path[i], w, h);
      continue;
    }
    const bool synced =
        sync(s, s.screen_addr[i], kRowPixels * 3 * kRows[i], false, "screenshot");
    if (!synced && s.targets->stop_case() != nullptr)
      return bad("pica: STOP %s screen %s frame %u", kScreen[i], s.targets->stop_case(), k);
    if (!synced)
      return bad("GL: frame %u %s screen: %s", k, kScreen[i],
                 s.targets->gl_failure() != nullptr ? s.targets->gl_failure() : "?");
    png::Image image;
    image.width = kRows[i], image.height = kRowPixels;
    image.rgba = static_cast<uint8_t*>(malloc(size_t(kRowPixels) * kRows[i] * 4));
    if (image.rgba == nullptr) return bad("out of memory");
    screen_shown(s.screen[i], kRows[i], image.rgba);
    const char* why;
    const bool ok = png::write(shot.path[i], image, &why);
    png::release(&image);
    if (!ok) return bad("%s: %s", shot.path[i], why);
    printf("pica-replay: wrote %s %ux%u\n", shot.path[i], kRows[i], kRowPixels);
  }
  return true;
}

// Frame record k (`size` bytes at `frame`, read whole): checked, then each record acted on, then
// the screens written if `shot` names frame k. False with g_line set, *stop as in act().
bool one_frame(State& s, const uint8_t* frame, uint32_t size, uint32_t k, const Shot* shot,
               bool* stop) {
  bool ok = check_frame(frame, size, k);
  s.gpu.begin_frame(k);
  s.k = k;
  if (s.force != nullptr && k >= s.force_from) s.gpu.set_renderer(s.force);
  // Between two frames the app draws its own (the present); the pipeline's record of the GL
  // state it set is not to be trusted after that.
  s.pipeline->forget_gl_state();
  // Not with the test hook, which stands in the pipeline's place, nor with alpha left unknown in
  // a buffer (Pipeline::unknown_buffers), which a copy in GL would not carry along.
  if (ok)
    s.once.start(frame, size, k, &s.gpu, s.pipeline, s.targets, s.vram, s.linear, kLinearSize,
                 (pipeline::levers & pipeline::kLeverBothEyes) != 0 || s.force != nullptr ||
                     s.pipeline->unknown_buffers() != 0,
                 (pipeline::levers & pipeline::kLeverBothEyes) != 0);
  for (uint32_t p = 16, n = 0; ok && p < size; p += u32(frame + p + 4), ++n) {
    if (s.poll != nullptr) s.poll(s.poll_ctx);
    ok = act(s, frame + p, k, n, stop);
  }
  // The draw the pipeline holds (pipeline.h, repeats) is drawn before the frame ends:
  // the app draws its own between frames.
  if (s.force != nullptr && s.force_done) {  // the test hook has stopped its draw
    s.gpu.set_renderer(s.pipeline);
    s.force = nullptr;
  }
  if (ok && !s.pipeline->draw_held()) ok = bad("GL: frame %u: a held draw failed", k);
  // After a STOP or FAIL too: the processor gets the pipeline back.
  if (!s.once.finish(&s.gpu, ok) && ok) ok = bad("GL: frame %u: draw-once: %s", k, s.once.failure());
  if (ok && s.expect_next < s.expect_end)
    ok = bad("frame %u: GX %s is not followed by the records it causes", k, kGxNames[s.gx]);
  if (ok && shot != nullptr && k == shot->frame) {
    ok = write_screens(s, *shot, k);
    if (!ok) *stop = s.targets->stop_case() != nullptr;  // a STOP, not a FAIL
  }
  return ok;
}

// The whole replay; false with g_line set, *stop as in act().
bool run(State& s, RecordAhead& ahead, FILE* data, FILE* index, const Shot* shot,
         uint32_t* frames, bool* stop) {
  uint8_t head[16];
  if (fread(head, 1, 16, data) != 16 || memcmp(head, "PICACAP", 8) != 0 || u32(head + 8) != kVersion ||
      u32(head + 12) != 16)
    return bad("capture.bin: the header is not \"PICACAP\", version 1, first frame at 16");
  if (fread(head, 1, 16, index) != 16 || memcmp(head, "PICAIDX", 8) != 0 || u32(head + 8) != kVersion ||
      u32(head + 12) != 16)
    return bad("index.bin: the header is not \"PICAIDX\", version 1, 16 bytes per entry");
  if (fseek(data, 0, SEEK_END) != 0) return bad("capture.bin: cannot seek");
  const uint64_t data_size = uint64_t(ftell(data));
  uint64_t at = 16;
  uint8_t* frame = nullptr;
  bool ok = true;
  uint32_t k = 0;
  for (uint8_t entry[16]; ok; ++k) {
    const size_t got = fread(entry, 1, 16, index);
    if (got == 0 && k > 0) break;
    if (got != 16) {
      ok = bad(k == 0 ? "index.bin: no frame was recorded" : "index.bin: entry %u is cut", k);
      break;
    }
    const uint32_t size = u32(entry + 4);
    const uint64_t offset = u32(entry + 8) | uint64_t(u32(entry + 12)) << 32;
    if (u32(entry) != k) ok = bad("index.bin: entry %u names frame %u", k, u32(entry));
    else if (offset != at)
      ok = bad("frame %u: index offset 0x%llX, the frame before ends at 0x%llX", k,
               (unsigned long long)offset, (unsigned long long)at);
    else if (size < 16 || size > data_size - at)
      ok = bad("frame %u: %u bytes do not fit in capture.bin", k, size);
    if (!ok) break;
    // Whole frames only: a frame record is read, then checked, then replayed.
    uint8_t* grown = static_cast<uint8_t*>(realloc(frame, size));
    if (grown == nullptr) {
      ok = bad("frame %u: out of memory", k);
      break;
    }
    frame = grown;
    if (fseek(data, long(at), SEEK_SET) != 0 || fread(frame, 1, size, data) != size) {
      ok = bad("frame %u: cannot read capture.bin", k);
      break;
    }
    if (once::plan_thread)
      ahead.before(data, index, frame, size, k, [&](const uint8_t* r, uint32_t n, uint32_t j) {
        if (check_frame(r, n, j))
          s.once.plan_ahead(r, n, j, k, s.gpu, s.vram, s.linear, kLinearSize,
                            (pipeline::levers & pipeline::kLeverBothEyes) != 0);
      });
    ok = one_frame(s, frame, size, k, shot, stop);
    at += size;
  }
  free(frame);
  *frames = k;
  if (ok && shot != nullptr && shot->frame >= k)
    ok = bad("frame %u: the recording has %u frames", shot->frame, k);
  return ok;
}

}  // namespace

int replay(const char* dir, const Shot* shot) {
  char path[4096];
  snprintf(path, sizeof path, "%s/capture.bin", dir);
  FILE* data = fopen(path, "rb");
  snprintf(path, sizeof path, "%s/index.bin", dir);
  FILE* index = fopen(path, "rb");
  RecordAhead ahead;  // before the State: its planner reads these records until it is gone
  State s;
  s.vram = static_cast<uint8_t*>(calloc(kVramSize, 1));
  s.linear = static_cast<uint8_t*>(calloc(kLinearSize, 1));
  targets::Targets targets(s.vram, s.linear);
  pipeline::Pipeline pipeline(targets, s.vram, s.linear);
  pipeline.hold_repeats();  // one_frame draws what is held
  s.targets = &targets;
  s.pipeline = &pipeline;
  s.gpu.set_renderer(&pipeline);
  if (once::plan_thread) s.once.thread();
  uint32_t frames = 0;
  bool stop = false, ok = false;
  const char* why = "";
  if (data == nullptr || index == nullptr)
    bad("%s: cannot open capture.bin and index.bin", dir);
  else if (s.vram == nullptr || s.linear == nullptr)
    bad("out of memory");
  else if (!headless::open(&why))
    bad("EGL: %s", why);
  else
    ok = run(s, ahead, data, index, shot, &frames, &stop);
  if (data != nullptr) fclose(data);
  if (index != nullptr) fclose(index);
  // The end of the replay is the last reader of VRAM: what a flush left is written now.
  if ((ok || stop) && !s.once.settle() && ok) ok = bad("GL: draw-once: %s", s.once.failure());
  const bool written = !(ok || stop) || targets.finish();
  if (!written && targets.stop_case() != nullptr) {
    // A buffer drawn into after a FLUSH is not written; the rest is. A replay that ran to its end
    // stops naming that; one that stopped before keeps its own line.
    if (ok) bad("pica: STOP %s after %u frames", targets.stop_case(), frames);
    ok = false;
    stop = true;
  } else if (!written) {
    ok = stop = false;
    bad("GL: the render targets could not be written back to VRAM: %s",
        targets.gl_failure() != nullptr ? targets.gl_failure() : "?");
  }
  int code = 2;
  if (ok || stop) {
    printf("pica-replay: memory VRAM crc32 %08X linear heap crc32 %08X\n",
           png::crc32(s.vram, kVramSize), png::crc32(s.linear, kLinearSize));
    if (ok) printf("pica: END after %u frames\n", frames);
    else printf("%s\n", g_line);
    code = ok ? 0 : 3;
  } else {
    printf("pica-replay: FAIL %s\n", g_line);
  }
  free(s.vram);
  free(s.linear);
  return code;
}

// --- one frame at a time (replay.h, Session) --------------------------------------------------
struct Session {
  State s;
  targets::Targets targets;
  pipeline::Pipeline pipeline;
  uint32_t next = 0;  // the frame record expected next
  bool over = false;  // a STOP or FAIL ended the replay
  Forced forced{s};   // the test hook (session_force_draw_stop)
  Session(uint8_t* vram, uint8_t* linear) : targets(vram, linear), pipeline(targets, vram, linear) {
    s.vram = vram;
    s.linear = linear;
    s.targets = &targets;
    s.pipeline = &pipeline;
    s.gpu.set_renderer(&pipeline);
    pipeline.hold_repeats();  // one_frame draws what is held
  }
};

Session* session_open() {
  uint8_t* vram = static_cast<uint8_t*>(calloc(kVramSize, 1));
  uint8_t* linear = static_cast<uint8_t*>(calloc(kLinearSize, 1));
  if (vram == nullptr || linear == nullptr) {
    free(vram);
    free(linear);
    return nullptr;
  }
  return new Session(vram, linear);
}

int session_frame(Session* session, const uint8_t* frame, uint32_t size, uint32_t k,
                  const Shot* shot) {
  if (session->over) {
    bad("the replay has ended");
    return 2;
  }
  bool stop = false;
  if (k != session->next) {
    bad("frame %u: frame %u was expected", k, session->next);
  } else if (profile::Scope parse(profile::kParse); one_frame(session->s, frame, size, k, shot, &stop)) {
    ++session->next;
    return 0;
  }
  session->over = true;
  return stop ? 3 : 2;
}

bool session_shot(Session* session, const Shot* shot) {
  return session->next > 0 && shot->frame + 1 == session->next &&
         write_screens(session->s, *shot, shot->frame);
}

const char* session_line(const Session*) { return g_line; }

const once::Counts& session_once_counts(const Session* session) { return session->s.once.counts(); }

void session_plan_thread(Session* session) { session->s.once.thread(); }
void session_plan_cpus(Session* session, uint32_t cpus) { session->s.once.thread_cpus(cpus); }

void session_plan_ahead(Session* session, const uint8_t* frame, uint32_t size, uint32_t k) {
  State& s = session->s;
  // A record that fails the check is left to session_frame(), which names what is wrong with it.
  if (session->over || k < session->next || !check_frame(frame, size, k)) return;
  s.once.plan_ahead(frame, size, k, session->next, s.gpu, s.vram, s.linear, kLinearSize,
                    (pipeline::levers & pipeline::kLeverBothEyes) != 0);
}

void session_poll(Session* session, void (*fn)(void*), void* ctx) {
  session->s.poll = fn, session->s.poll_ctx = ctx;
  session->s.pipeline->poll(fn, ctx);
}

void session_leave_out_draws(Session* session) {
  session->pipeline.leave_out(&leave_out_draw, &session->s);
}
uint32_t session_left_out_kinds(const Session* session) { return session->s.kinds; }
const char* session_left_out_line(const Session* session, uint32_t i) {
  return i < session->s.kinds ? session->s.kind[i] : nullptr;
}
uint64_t session_left_out_draws(const Session* session) { return session->s.left_out; }
void session_force_draw_stop(Session* session, uint32_t frame) {
  State& s = session->s;
  s.force = &session->forced;
  s.force_from = frame;
  s.force_done = false;
}

const uint8_t* session_screen(Session* session, int screen, uint32_t* rows) {
  if (screen < 0 || screen > 1) return nullptr;
  State& s = session->s;
  *rows = kRows[screen];
  if (s.screen[screen] == nullptr) return nullptr;
  if (!s.once.settle(physical(s.screen_addr[screen]), kRowPixels * 3 * kRows[screen])) return nullptr;
  if (!sync(s, s.screen_addr[screen], kRowPixels * 3 * kRows[screen], false,
            "screen read from memory (digest)")) {
    if (s.targets->stop_case() != nullptr)
      bad("pica: STOP %s screen %s", kScreen[screen], s.targets->stop_case());
    else
      bad("GL: the %s screen: %s", kScreen[screen],
          s.targets->gl_failure() != nullptr ? s.targets->gl_failure() : "?");
    return nullptr;
  }
  return s.screen[screen];
}

uint32_t session_screen_changes(const Session* session) { return session->s.screen_changes; }
uint32_t session_screen_changes_of(const Session* session, int screen) {
  return screen >= 0 && screen <= 1 ? session->s.screen_changes_of[screen] : 0;
}

bool session_screen_loaded(const Session* session, int screen) {
  return screen >= 0 && screen <= 1 && session->s.screen[screen] != nullptr;
}

uint32_t session_screen_texture(Session* session, int screen, uint32_t* rows, uint32_t* gl_w,
                                uint32_t* gl_h) {
  if (screen < 0 || screen > 1) return 0;
  State& s = session->s;
  *rows = kRows[screen];
  if (s.screen[screen] == nullptr) return 0;
  if (!s.once.settle(physical(s.screen_addr[screen]), kRowPixels * 3 * kRows[screen])) {
    bad("GL: the %s screen: draw-once: %s", kScreen[screen], s.once.failure());
    return 0;
  }
  const uint32_t texture =
      s.targets->screen_texture(physical(s.screen_addr[screen]), kRows[screen], screen, gl_w, gl_h);
  if (texture == 0 && s.targets->stop_case() != nullptr)
    bad("pica: STOP %s screen %s", kScreen[screen], s.targets->stop_case());
  else if (texture == 0)
    bad("GL: the %s screen: %s", kScreen[screen],
        s.targets->gl_failure() != nullptr ? s.targets->gl_failure() : "not in memory");
  return texture;
}

// --- the renderer's part of a savestate -------------------------------------------------------
namespace {

// renderer.bin: the magic, u32 version, u32 the next frame, then records (u32 type, u32 payload
// size, the payload), all little-endian, the last one END.
constexpr char kStateMagic[8] = {'P', 'I', 'C', 'A', 'S', 'R', 'N', '1'};
constexpr uint32_t kStateVersion = 1;
constexpr uint32_t kStateEnd = 0, kStateGpu = 1, kStateScreens = 2, kStateVram = 3, kStateLinear = 4;
constexpr uint32_t kStatePage = 0x1000;

bool page_zero(const uint8_t* p) {
  for (uint32_t i = 0; i < kStatePage; ++i)
    if (p[i] != 0) return false;
  return true;
}

// The runs of pages of `mem` (`size` bytes) that are not all zero, each a record of `type`:
// u32 offset, then the pages.
bool put_pages(FILE* f, uint32_t type, const uint8_t* mem, uint32_t size) {
  for (uint32_t at = 0; at < size;) {
    if (page_zero(mem + at)) {
      at += kStatePage;
      continue;
    }
    uint32_t end = at + kStatePage;
    while (end < size && !page_zero(mem + end)) end += kStatePage;
    const uint32_t head[3] = {type, 4 + (end - at), at};
    if (fwrite(head, 4, 3, f) != 3 || fwrite(mem + at, 1, end - at, f) != end - at) return false;
    at = end;
  }
  return true;
}

}  // namespace

bool session_save(Session* session, const char* path) {
  if (session->over) return bad("renderer state: the replay has ended");
  State& s = session->s;
  if (s.gpu.status().stop != pica::Stop::kNone) return bad("renderer state: the processor stopped");
  if (s.expect_next < s.expect_end) return bad("renderer state: a GX command's records are pending");
  if (session->pipeline.unknown_buffers() != 0)
    return bad("renderer state: %u colour buffers with their alpha left unknown (pipeline.h) are not stored",
               session->pipeline.unknown_buffers());
  if (const char* why = session->targets.save_refusal())
    return bad("renderer state: %s is not stored", why);
  // What GL holds of memory goes there: memory is then the whole picture.
  if (!s.once.settle()) return bad("renderer state: GL: draw-once: %s", s.once.failure());
  if (!session->targets.finish()) {
    if (session->targets.stop_case() != nullptr) return bad("renderer state: %s", session->targets.stop_case());
    return bad("renderer state: GL: %s",
               session->targets.gl_failure() != nullptr ? session->targets.gl_failure() : "?");
  }
  char tmp[4200];
  if (snprintf(tmp, sizeof tmp, "%s.tmp", path) >= int(sizeof tmp)) return bad("renderer state: the path is too long");
  FILE* f = fopen(tmp, "wb");
  if (f == nullptr) return bad("renderer state: cannot create %s", tmp);
  const uint32_t gpu_bytes = uint32_t(pica::Gpu::state_bytes());
  uint8_t* gpu = static_cast<uint8_t*>(calloc(gpu_bytes, 1));
  bool ok = gpu != nullptr;
  if (ok) s.gpu.save_state(gpu);
  const uint32_t head[2] = {kStateVersion, session->next};
  const uint32_t screens[4] = {s.screen[0] != nullptr ? 1u : 0u, s.screen_addr[0],
                               s.screen[1] != nullptr ? 1u : 0u, s.screen_addr[1]};
  const uint32_t gpu_head[2] = {kStateGpu, gpu_bytes}, screens_head[2] = {kStateScreens, 16},
                 end[2] = {kStateEnd, 0};
  ok = ok && fwrite(kStateMagic, 1, 8, f) == 8 && fwrite(head, 4, 2, f) == 2 &&
       fwrite(gpu_head, 4, 2, f) == 2 && fwrite(gpu, 1, gpu_bytes, f) == gpu_bytes &&
       fwrite(screens_head, 4, 2, f) == 2 && fwrite(screens, 4, 4, f) == 4 &&
       put_pages(f, kStateVram, s.vram, kVramSize) && put_pages(f, kStateLinear, s.linear, kLinearSize) &&
       fwrite(end, 4, 2, f) == 2;
  free(gpu);
  ok = fflush(f) == 0 && fsync(fileno(f)) == 0 && ok;
  ok = fclose(f) == 0 && ok;
  if (!ok || rename(tmp, path) != 0) {
    remove(tmp);
    return bad("renderer state: cannot write %s", path);
  }
  return true;
}

Session* session_open_state(const char* path, uint32_t* frame) {
  FILE* f = fopen(path, "rb");
  if (f == nullptr) {
    bad("renderer state: cannot open %s", path);
    return nullptr;
  }
  Session* session = session_open();
  uint8_t* gpu = static_cast<uint8_t*>(malloc(pica::Gpu::state_bytes()));
  const char* why = session == nullptr || gpu == nullptr ? "out of memory" : nullptr;
  char magic[8];
  uint32_t head[2] = {};
  if (why == nullptr && (fread(magic, 1, 8, f) != 8 || fread(head, 4, 2, f) != 2 ||
                         memcmp(magic, kStateMagic, 8) != 0 || head[0] != kStateVersion))
    why = "not a renderer state of this version";
  uint32_t seen_gpu = 0, seen_screens = 0;
  uint32_t screens[4] = {};
  for (bool end = false; why == nullptr && !end;) {
    uint32_t rec[2];
    if (fread(rec, 4, 2, f) != 2) {
      why = "the file ends early";
      break;
    }
    const uint32_t type = rec[0], n = rec[1];
    if (type == kStateEnd) {
      end = n == 0;
      if (!end) why = "an END record with a payload";
    } else if (type == kStateGpu) {
      if (n != pica::Gpu::state_bytes() || seen_gpu++ != 0 || fread(gpu, 1, n, f) != n ||
          !session->s.gpu.load_state(gpu, n))
        why = "the GPU record is not this build's or holds what no list leaves";
    } else if (type == kStateScreens) {
      if (n != 16 || seen_screens++ != 0 || fread(screens, 4, 4, f) != 4 || screens[0] > 1 || screens[2] > 1)
        why = "the SCREENS record is malformed";
    } else if (type == kStateVram || type == kStateLinear) {
      const uint32_t size = type == kStateVram ? kVramSize : kLinearSize;
      uint8_t* mem = type == kStateVram ? session->s.vram : session->s.linear;
      uint32_t at = 0;
      if (n < 4 + kStatePage || (n - 4) % kStatePage != 0 || fread(&at, 4, 1, f) != 1 ||
          at % kStatePage != 0 || n - 4 > size || at > size - (n - 4) || fread(mem + at, 1, n - 4, f) != n - 4)
        why = "a memory record is malformed or lies outside its memory";
    } else {
      why = "a record of unknown type";
    }
  }
  if (why == nullptr && (seen_gpu != 1 || seen_screens != 1)) why = "the GPU or SCREENS record is missing";
  if (why == nullptr && fgetc(f) != EOF) why = "bytes after the END record";
  fclose(f);
  free(gpu);
  // Each screen loaded at the save is shown again from the same framebuffer, as load_screens()
  // placed it (its whole framebuffer inside VRAM or the linear heap).
  for (int i = 0; why == nullptr && i < 2; ++i) {
    if (screens[2 * i] == 0) continue;
    State& s = session->s;
    s.screen_addr[i] = screens[2 * i + 1];
    s.screen[i] = place(s, s.screen_addr[i], kRowPixels * 3 * kRows[i]);
    if (s.screen[i] == nullptr) why = "a screen's framebuffer lies outside VRAM and the linear heap";
  }
  if (why != nullptr) {
    bad("renderer state: %s: %s", path, why);
    if (session != nullptr) session_close(session);
    return nullptr;
  }
  session->next = head[1];
  *frame = head[1];
  return session;
}

uint32_t session_next(const Session* session) { return session->next; }

void session_close(Session* session) {
  uint8_t* vram = session->s.vram;
  uint8_t* linear = session->s.linear;
  delete session;
  free(vram);
  free(linear);
}
