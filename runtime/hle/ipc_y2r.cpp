// The YUV-to-RGB converter "y2r:u".
// Command headers: 3dbrew "Camera Services" (https://www.3dbrew.org/wiki/Camera_Services),
// section y2r:u; each command's request and reply: its own saved page, named at its case
// (3dbrew "Y2R:PingProcess" and the other Y2R command pages). These pages are listed in
// docs/reference/SOURCES.md. Only the commands below are answered; any other command stops by
// name. StartConversion converts the whole picture before its reply (an assumption, at its case).
#include "ipc.h"
#include "state.h"

#include <stdlib.h>
#include <string.h>

#include "handles.h"
#include "svc_handlers.h"
#include "threads.h"

namespace {
bool g_driver = false;   // DriverInitialize was answered and DriverFinalize has not come yet
bool g_end_interrupt = false;   // SetTransferEndInterrupt: signal the event when a transfer ends
// GetTransferEndEvent: the event y2r signals at a transfer's end, made by the first request. y2r
// keeps one reference to it.
KObject* g_end_event = nullptr;
// The settings the Set* commands leave for StartConversion; kStateNone in a field none has set.
StateY2rSettings g_set = [] {
  StateY2rSettings s;
  memset(&s, 0xFF, sizeof s);
  return s;
}();

// The enums' last values (3dbrew "Camera Services", section y2r:u: InputFormat 0-4, OutputFormat
// 0-3, Rotation 0-3, BlockAlignment 0-1, StandardCoefficient 0-3).
constexpr uint32_t kInputFormatMax = 4, kOutputFormatMax = 3, kRotationMax = 3,
                   kBlockAlignmentMax = 1, kCoefficientMax = 3;

// The guest bytes a transfer of `t.size` bytes covers: `unit` bytes, then `gap` bytes skipped,
// and so on; the last unit has no gap after it. 0 when the transfer is not one (size or unit 0,
// a negative gap, or more than 4 GiB).
// ASSUMPTION: Transfer Unit and Transfer Stride (3dbrew "Y2R:SetSendingY", "Y2R:SetReceiving")
// are the bytes moved in one go and the bytes skipped after them: word 4 holds a gap, not a full
// stride; flips if a saved page or the device shows word 4 as the distance between unit starts.
uint64_t transfer_span(const StateY2rTransfer& t) {
  const int32_t unit = int16_t(t.unit), gap = int16_t(t.gap);
  if (t.size == 0 || unit <= 0 || gap < 0) return 0;
  const uint64_t full = t.size / uint32_t(unit), rest = t.size % uint32_t(unit);
  const uint64_t span = full * uint64_t(unit + gap) + rest - (rest == 0 ? uint32_t(gap) : 0);
  return span <= 0xFFFFFFFFull ? span : 0;
}
// Whether `t` is a transfer into guest memory (writable for the output), or not set at all; with
// `ranges`, a load's check, into a state's ranges instead.
bool transfer_ok(const StateY2rTransfer& t, bool out, const StateRange* ranges = nullptr,
                 uint32_t ranges_n = 0) {
  if (t.addr == kStateNone && t.size == kStateNone && t.unit == kStateNone && t.gap == kStateNone)
    return true;
  const uint64_t span = transfer_span(t);
  if (span == 0) return false;
  if (ranges != nullptr) {
    const uint32_t len = uint32_t(span);
    if (state_range_ok(ranges, ranges_n, t.addr, len, out)) return true;
    // A stored read-only range still refuses the output; a range freed since the transfer was
    // set is accepted while the span lies in the heap or linear reservation, and convert()
    // checks the live buffers again at StartConversion.
    if (out && state_range_ok(ranges, ranges_n, t.addr, len, false)) return false;
    return state_reservation_ok(t.addr, len);
  }
  return guest_range_ok(t.addr, uint32_t(span)) &&
         (!out || guest_range_writable(t.addr, uint32_t(span)));
}
// SetSendingY/U/V and SetReceiving: words 1-4 address, size, s16 unit, s16 stride; word 5 the
// handle descriptor (0: one handle, copied) and word 6 the process, usually 0xFFFF8001 (3dbrew
// "Y2R:SetSendingY", "Y2R:SetReceiving").
void set_transfer(const uint32_t* cmd, const char* name, StateY2rTransfer* to, bool out) {
  if (cmd[5] != 0 || cmd[6] != kHandleCurrentProcess)
    hle_stop("y2r:u %s for process handle 0x%08x (descriptor 0x%08x)", name, unsigned(cmd[6]),
             unsigned(cmd[5]));
  const StateY2rTransfer t = {cmd[1], cmd[2], cmd[3] & 0xFFFF, cmd[4] & 0xFFFF};
  if (transfer_span(t) == 0)
    hle_stop("y2r:u %s 0x%x bytes, unit %d, stride %d", name, unsigned(t.size),
             int(int16_t(t.unit)), int(int16_t(t.gap)));
  if (!transfer_ok(t, out))
    hle_stop("y2r:u %s at 0x%08x, 0x%llx bytes: not %sguest memory", name, unsigned(t.addr),
             (unsigned long long)transfer_span(t), out ? "writable " : "");
  *to = t;
}
// --- the conversion (StartConversion) ------------------------------------------------------
// Host copies of the transfers' streams, grown as needed: the Y, U and V input and the output.
uint8_t* g_buf[4] = {};
size_t g_buf_size[4] = {};
uint8_t* buffer(int k, size_t n) {
  if (g_buf_size[k] < n) {
    uint8_t* p = static_cast<uint8_t*>(realloc(g_buf[k], n));
    if (p == nullptr) hle_stop("y2r:u StartConversion: no host memory for 0x%zx bytes", n);
    g_buf[k] = p;
    g_buf_size[k] = n;
  }
  return g_buf[k];
}
// The transfer's guest bytes as one stream (`unit` bytes, `gap` skipped, ...), and back.
void gather(const StateY2rTransfer& t, uint8_t* to) {
  const uint32_t unit = int16_t(t.unit), step = unit + uint32_t(int16_t(t.gap));
  for (uint32_t off = 0, at = t.addr; off < t.size; off += unit, at += step)
    memcpy(to + off, reinterpret_cast<const uint8_t*>(uintptr_t(at)),
           t.size - off < unit ? t.size - off : unit);
}
void scatter(const StateY2rTransfer& t, const uint8_t* from) {
  const uint32_t unit = int16_t(t.unit), step = unit + uint32_t(int16_t(t.gap));
  for (uint32_t off = 0, at = t.addr; off < t.size; off += unit, at += step)
    memcpy(reinterpret_cast<uint8_t*>(uintptr_t(at)), from + off,
           t.size - off < unit ? t.size - off : unit);
}
// A pixel's place in an 8x8 tile: x and y's bits interleaved, x's lowest first (gbatek "3DS GPU",
// "3DS Video Texture Swizzling"; as pica::tiled_index in runtime/pica/pica.h).
uint32_t morton(uint32_t x, uint32_t y) {
  return (x & 1) | (y & 1) << 1 | (x & 2) << 1 | (y & 2) << 2 | (x & 4) << 2 | (y & 4) << 3;
}
// The coefficient registers (gbatek "3DS Video Y2R Registers", Y2R_MULTIPLIER_* and
// Y2R_OFFSET_*): the multipliers in 1/0x100, the offsets added after the multiplications in
// 1/0x1000 of 0x80, that is in 1/32 of a pixel value:
//   R = Y*y_a + V*r_v + r_off,  G = Y*y_a - V*g_v - U*g_u + g_off,  B = Y*y_a + U*b_u + b_off
// clipped to 0..0xFF.
struct Coefficients {
  int32_t y_a, r_v, g_v, g_u, b_u, r_off, g_off, b_off;
};
// StandardCoefficient 2 is COEFFICIENT_ITU_R_BT_601_SCALING (3dbrew "Camera Services", section
// y2r:u): ITU-R BT.601 with the "scaled" (limited) digital ranges, Y 16-235 and Cb, Cr 16-240
// about 128. From BT.601's E'Y = 0.299 E'R + 0.587 E'G + 0.114 E'B and its quantization
// Y = 219 E'Y + 16, C = 224 E'C + 128, back to 0-255 RGB:
//   R = 255/219 (Y-16) + 1.402 x 255/224 (V-128)
//   G = 255/219 (Y-16) - 0.714136 x 255/224 (V-128) - 0.344136 x 255/224 (U-128)
//   B = 255/219 (Y-16) + 1.772 x 255/224 (U-128)
// times 0x100, rounded: 298, 409, 208, 100, 516; each offset is what makes Y 16, U and V 128
// give 0 with these multipliers (gbatek: "those offsets need to be matched to the
// multipliers"): -(16 x 298 + 128 x 409) / 8 = -7140, (-16 x 298 + 128 x (208 + 100)) / 8 =
// 4332, -(16 x 298 + 128 x 516) / 8 = -8852.
// ASSUMPTION: StandardCoefficient 2 sets these registers (ITU-R BT.601 is cited by name; no page
// gives the 3DS's numbers); flips if the device shows different converted bytes.
constexpr Coefficients kBt601Scaling = {298, 409, 208, 100, 516, -7140, 4332, -8852};

// ASSUMPTION: the hardware rounds each sum to the nearest value (+0x80 before >> 8); flips if a
// conversion's bytes are seen to differ by one from it.
inline uint8_t clip(int32_t v) { return uint8_t(v < 0 ? 0 : v > 0xFF00 ? 0xFF : (v + 0x80) >> 8); }

const char* unset_name(const StateY2rSettings& s) {
  if (s.input_format == kStateNone) return "SetInputFormat";
  if (s.output_format == kStateNone) return "SetOutputFormat";
  if (s.rotation == kStateNone) return "SetRotation";
  if (s.block_alignment == kStateNone) return "SetBlockAlignment";
  if (s.line_width == kStateNone) return "SetInputLineWidth";
  if (s.lines == kStateNone) return "SetInputLines";
  if (s.coefficient == kStateNone) return "SetStandardCoefficient";
  if (s.y.addr == kStateNone) return "SetSendingY";
  if (s.u.addr == kStateNone) return "SetSendingU";
  if (s.v.addr == kStateNone) return "SetSendingV";
  if (s.out.addr == kStateNone) return "SetReceiving";
  return nullptr;
}

// Converts the whole picture the settings name: input YUV420 with separate 8-bit Y, U and V
// planes, output RGB 24-bit in 8x8 tiles, no rotation, StandardCoefficient 2. Anything else
// stops by name.
void convert() {
  const StateY2rSettings& s = g_set;
  if (const char* name = unset_name(s)) hle_stop("y2r:u StartConversion without %s", name);
  if (s.input_format != 1 || s.output_format != 1 || s.rotation != 0 || s.block_alignment != 1 ||
      s.coefficient != 2)
    hle_stop("y2r:u StartConversion: input %u, output %u, rotation %u, block alignment %u, "
             "coefficient %u", unsigned(s.input_format), unsigned(s.output_format),
             unsigned(s.rotation), unsigned(s.block_alignment), unsigned(s.coefficient));
  const uint32_t w = s.line_width, h = s.lines;
  // Whole 8-line blocks only: gbatek's last smaller block is not implemented.
  if (h % 8 != 0) hle_stop("y2r:u StartConversion: %u lines", unsigned(h));
  // YUV420: one U and one V per 2x2 pixels; each stream exactly one picture.
  if (s.y.size != w * h || s.u.size != (w / 2) * (h / 2) || s.v.size != (w / 2) * (h / 2) ||
      s.out.size != w * h * 3)
    hle_stop("y2r:u StartConversion: sizes Y 0x%x U 0x%x V 0x%x out 0x%x for %ux%u",
             unsigned(s.y.size), unsigned(s.u.size), unsigned(s.v.size), unsigned(s.out.size),
             unsigned(w), unsigned(h));
  // The Set* commands checked the buffers when they were set; the guest may have freed or
  // unmapped one since, so check each again before the host reads or writes it.
  const struct { const char* name; const StateY2rTransfer* t; bool out; } uses[] = {
      {"Y", &s.y, false}, {"U", &s.u, false}, {"V", &s.v, false}, {"receiving", &s.out, true}};
  for (const auto& use : uses)
    if (!transfer_ok(*use.t, use.out))
      hle_stop("y2r:u StartConversion: the %s buffer at 0x%08x, 0x%llx bytes, is no longer %sguest "
               "memory", use.name, unsigned(use.t->addr), (unsigned long long)transfer_span(*use.t),
               use.out ? "writable " : "");
  uint8_t* ys = buffer(0, s.y.size);
  uint8_t* us = buffer(1, s.u.size);
  uint8_t* vs = buffer(2, s.v.size);
  uint8_t* out = buffer(3, s.out.size);
  gather(s.y, ys);
  gather(s.u, us);
  gather(s.v, vs);
  const Coefficients& c = kBt601Scaling;
  for (uint32_t y = 0; y < h; ++y)
    for (uint32_t x = 0; x < w; ++x) {
      const int32_t Y = ys[y * w + x], U = us[(y / 2) * (w / 2) + x / 2],
                    V = vs[(y / 2) * (w / 2) + x / 2];
      const int32_t base = Y * c.y_a;
      const uint8_t r = clip(base + V * c.r_v + 8 * c.r_off);
      const uint8_t g = clip(base - V * c.g_v - U * c.g_u + 8 * c.g_off);
      const uint8_t b = clip(base + U * c.b_u + 8 * c.b_off);
      // BLOCK_8_BY_8 (3dbrew "Camera Services", section y2r:u: "morton swizzled. Used when
      // outputting to a GPU texture"): 8 lines at a time, their 8x8 tiles left to right, the
      // pixels of a tile in Morton order.
      // ASSUMPTION: OUTPUT_RGB_24's 3 bytes are B, G, R in memory, the PICA200's RGB8 texture
      // order (runtime/pica/texture.h; gbatek "3DS GPU", "3DS GPU Texture Formats"); flips if a
      // saved page or the device shows R, G, B in memory.
      uint8_t* p = out + 3 * size_t((y / 8) * (w * 8) + (x / 8) * 64 + morton(x % 8, y % 8));
      p[0] = b;
      p[1] = g;
      p[2] = r;
    }
  // --capture's write tracking: the bytes are written here, not by the guest.
  capture_will_write(s.out.addr, uint32_t(transfer_span(s.out)));
  scatter(s.out, out);
}

// A Set* command of one word: a value up to `max` (an s16 when `s16`), stored in *to; the reply
// is the result.
void set_word(uint32_t* cmd, const char* name, uint32_t min, uint32_t max, bool s16, uint32_t* to) {
  const int32_t v = s16 ? int32_t(int16_t(cmd[1] & 0xFFFF)) : int32_t(cmd[1]);
  if (v < int32_t(min) || v > int32_t(max)) hle_stop("y2r:u %s %d", name, int(v));
  *to = uint32_t(v);
  cmd[0] = ipc_header(cmd[0] >> 16, 1, 0);
  cmd[1] = 0;   // result
}
}

void y2r_request(uint32_t* cmd) {
  switch (cmd[0]) {
    case 0x002A0000:  // PingProcess (3dbrew "Y2R:PingProcess")
      // No request words; reply word 2 "u8, Connected Number".
      // ASSUMPTION: the Connected Number counts the processes connected to y2r, here only the
      // requesting process: 1; flips if a 3DS or a saved page shows another answer.
      cmd[0] = ipc_header(0x2A, 2, 0);
      cmd[1] = 0;               // result
      cmd[2] = 1;               // Connected Number
      return;
    case 0x002B0000:  // DriverInitialize (3dbrew "Y2R:DriverInitialize")
      // No request words; the reply is the result. Stop if initialized already.
      if (g_driver) hle_stop("y2r:u DriverInitialize twice");
      g_driver = true;
      cmd[0] = ipc_header(0x2B, 1, 0);
      cmd[1] = 0;               // result
      return;
    case 0x002C0000:  // DriverFinalize (3dbrew "Y2R:DriverFinalize")
      // No request words; the reply is the result.
      if (!g_driver) hle_stop("y2r:u DriverFinalize before DriverInitialize");
      g_driver = false;
      cmd[0] = ipc_header(0x2C, 1, 0);
      cmd[1] = 0;               // result
      return;
    case 0x000D0040:  // SetTransferEndInterrupt (3dbrew "Y2R:SetTransferEndInterrupt")
      // Word 1 "u8, 0 = Disable, 1 = Enable".
      if ((cmd[1] & 0xFF) > 1) hle_stop("y2r:u SetTransferEndInterrupt %u", unsigned(cmd[1] & 0xFF));
      g_end_interrupt = (cmd[1] & 0xFF) == 1;
      cmd[0] = ipc_header(0x0D, 1, 0);
      cmd[1] = 0;               // result
      return;
    case 0x000F0000:  // GetTransferEndEvent (3dbrew "Y2R:GetTransferEndEvent")
      // No request words; reply word 3 "Event Handle" (word 2 the handle descriptor 0: one
      // handle, copied; 3dbrew "IPC").
      // ASSUMPTION: the event is STICKY; flips if a caller waits on it twice for one conversion
      // without a ClearEvent between.
      if (g_end_event == nullptr) {
        g_end_event = object_new(ObjKind::event);
        g_end_event->a = kResetSticky;
        object_retain(g_end_event);
      }
      cmd[0] = ipc_header(0x0F, 1, 2);
      cmd[1] = 0;               // result
      cmd[2] = 0;               // handle descriptor: one handle, copied
      cmd[3] = handle_open(g_end_event);
      return;
    case 0x00270000:  // StopConversion (3dbrew "Y2R:StopConversion")
      // No request words; the reply is the result. A conversion here runs whole inside
      // StartConversion, so none is ever under way.
      cmd[0] = ipc_header(0x27, 1, 0);
      cmd[1] = 0;               // result
      return;
    case 0x00280000:  // IsBusyConversion (3dbrew "Y2R:IsBusyConversion")
      // No request words; reply word 2 "u8, 0 = Not Busy, 1 = Busy". Never busy here: a
      // conversion is done when StartConversion's reply is written.
      cmd[0] = ipc_header(0x28, 2, 0);
      cmd[1] = 0;               // result
      cmd[2] = 0;               // not busy
      return;
    // The settings, in the order each request names them. Each request is the header and one
    // word (the command's page); the reply is the result. A value outside its enum or range stops.
    case 0x00010040:  // SetInputFormat (3dbrew "Y2R:SetInputFormat"); InputFormat 0-4
      set_word(cmd, "SetInputFormat", 0, kInputFormatMax, false, &g_set.input_format);
      return;
    case 0x00030040:  // SetOutputFormat (3dbrew "Y2R:SetOutputFormat"); OutputFormat 0-3
      set_word(cmd, "SetOutputFormat", 0, kOutputFormatMax, false, &g_set.output_format);
      return;
    case 0x00050040:  // SetRotation (3dbrew "Y2R:SetRotation"); Rotation 0-3
      set_word(cmd, "SetRotation", 0, kRotationMax, false, &g_set.rotation);
      return;
    case 0x00070040:  // SetBlockAlignment (3dbrew "Y2R:SetBlockAlignment"); 0-1
      set_word(cmd, "SetBlockAlignment", 0, kBlockAlignmentMax, false, &g_set.block_alignment);
      return;
    case 0x001A0040:  // SetInputLineWidth (3dbrew "Y2R:SetInputLineWidth")
      // "s16, Line Width"; the converter's width is in 8-pixel units, 8-1016 (gbatek "3DS Video
      // Y2R Registers", Y2R_WIDTH): another width stops.
      set_word(cmd, "SetInputLineWidth", 8, 1016, true, &g_set.line_width);
      if (g_set.line_width % 8 != 0)
        hle_stop("y2r:u SetInputLineWidth %u", unsigned(g_set.line_width));
      return;
    case 0x001C0040:  // SetInputLines (3dbrew "Y2R:SetInputLines")
      // "s16, Lines"; the converter's height is 1-1023 (gbatek "3DS Video Y2R Registers",
      // Y2R_HEIGHT).
      set_word(cmd, "SetInputLines", 1, 1023, true, &g_set.lines);
      return;
    case 0x00200040:  // SetStandardCoefficient (3dbrew "Y2R:SetStandardCoefficient"); 0-3
      set_word(cmd, "SetStandardCoefficient", 0, kCoefficientMax, false, &g_set.coefficient);
      return;
    case 0x00220040:  // SetAlpha (3dbrew "Y2R:SetAlpha")
      // "s16, Alpha"; the register keeps 8 bits (gbatek "3DS Video Y2R Registers", Y2R_ALPHA):
      // a value above 0xFF stops.
      set_word(cmd, "SetAlpha", 0, 0xFF, true, &g_set.alpha);
      return;
    case 0x00100102:  // SetSendingY (3dbrew "Y2R:SetSendingY")
      set_transfer(cmd, "SetSendingY", &g_set.y, false);
      cmd[0] = ipc_header(0x10, 1, 0);
      cmd[1] = 0;               // result
      return;
    case 0x00110102:  // SetSendingU (3dbrew "Y2R:SetSendingU")
      set_transfer(cmd, "SetSendingU", &g_set.u, false);
      cmd[0] = ipc_header(0x11, 1, 0);
      cmd[1] = 0;               // result
      return;
    case 0x00120102:  // SetSendingV (3dbrew "Y2R:SetSendingV")
      set_transfer(cmd, "SetSendingV", &g_set.v, false);
      cmd[0] = ipc_header(0x12, 1, 0);
      cmd[1] = 0;               // result
      return;
    case 0x00180102:  // SetReceiving (3dbrew "Y2R:SetReceiving")
      set_transfer(cmd, "SetReceiving", &g_set.out, true);
      cmd[0] = ipc_header(0x18, 1, 0);
      cmd[1] = 0;               // result
      return;
    case 0x00260000:  // StartConversion (3dbrew "Y2R:StartConversion")
      // No request words; the reply is the result.
      // ASSUMPTION: the whole conversion is done here, before the reply, and the transfer-end
      // event is signalled then (when SetTransferEndInterrupt enabled it and GetTransferEndEvent
      // has made the event); flips if a caller is seen to need the converter running while it
      // does something else between StartConversion and the event wait.
      convert();
      if (g_end_interrupt && g_end_event != nullptr) threads_signal(g_end_event);
      cmd[0] = ipc_header(0x26, 1, 0);
      cmd[1] = 0;               // result
      return;
    default:
      hle_stop("service y2r:u command 0x%08x", unsigned(cmd[0]));
  }
}

// --- savestates (state.h): the driver's flag, the transfer-end flag, the transfer-end event
// (y2r's own reference, as an index) and the settings -----------------------------------------
void y2r_state_account() { object_account(g_end_event); }
void y2r_state_save(StateY2r* s, StateY2rConv* e) {
  s->driver = g_driver;
  e->end_interrupt = g_end_interrupt;
  e->end_event = state_index(g_end_event);
  e->settings = g_set;
}
const char* y2r_state_check(const StateY2r& s, const StateY2rConv& e, const StateObject* objects,
                            uint32_t n, const StateRange* ranges, uint32_t ranges_n) {
  // The flags are bools; the event, made STICKY by GetTransferEndEvent, if there is one; each
  // setting unset or a value its command takes, each transfer unset or in the state's memory.
  const StateY2rSettings& t = e.settings;
  auto in = [](uint32_t v, uint32_t lo, uint32_t hi) {
    return v == kStateNone || (v >= lo && v <= hi);
  };
  const bool set_ok = in(t.input_format, 0, kInputFormatMax) &&
                      in(t.output_format, 0, kOutputFormatMax) && in(t.rotation, 0, kRotationMax) &&
                      in(t.block_alignment, 0, kBlockAlignmentMax) &&
                      in(t.line_width, 8, 1016) &&
                      (t.line_width == kStateNone || t.line_width % 8 == 0) &&
                      in(t.lines, 1, 1023) && in(t.coefficient, 0, kCoefficientMax) &&
                      in(t.alpha, 0, 0xFF) && transfer_ok(t.y, false, ranges, ranges_n) &&
                      transfer_ok(t.u, false, ranges, ranges_n) &&
                      transfer_ok(t.v, false, ranges, ranges_n) &&
                      transfer_ok(t.out, true, ranges, ranges_n);
  const bool ok = set_ok && s.driver <= 1 && e.end_interrupt <= 1 &&
                  state_index_ok(e.end_event, objects, n, ObjKind::event) &&
                  (e.end_event == kStateNone || objects[e.end_event].a == kResetSticky);
  return ok ? nullptr : "the y2r:u record is malformed";
}
void y2r_state_load(const StateY2r& s, const StateY2rConv& e, KObject* const* objects) {
  g_driver = s.driver != 0;
  g_end_interrupt = e.end_interrupt != 0;
  g_end_event = state_object(e.end_event, objects);
  g_set = e.settings;
}
