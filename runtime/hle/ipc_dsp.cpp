// The audio service "dsp::DSP": its protocol and pipe commands. Command headers: 3dbrew "DSP
// Services"
// (https://www.3dbrew.org/wiki/DSP_Services); each command's request and reply: its own saved
// page (see docs/reference/SOURCES.md). The DSP's firmware is never run here.
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "../guest/ranges.h"
#include "handles.h"
#include "ipc.h"
#include "state.h"
#include "svc_handlers.h"
#include "threads.h"

namespace {

// LoadComponent was answered: the component counts as loaded (it is answered once).
bool g_loaded = false;

// RegisterInterruptEvents: the event registered for interrupt 2 (pipes), channel 2 (audio). The
// DSP keeps one reference to it; SetSemaphore signals it.
KObject* g_pipe_event = nullptr;

// GetSemaphoreEventHandle: the event of the DSP semaphore, made by the first request. The DSP
// keeps one reference; the caller gets a handle.
KObject* g_semaphore_event = nullptr;

// DSP memory: 0x80000 bytes at 0x1FF00000, read-write for the application (3dbrew "Memory
// layout", https://www.3dbrew.org/wiki/Memory_layout, and "DSP:LoadComponent",
// https://www.3dbrew.org/wiki/DSP:LoadComponent). Mapped, zero-filled, when LoadComponent
// succeeds.
constexpr uint32_t kDspMemory = 0x1FF00000, kDspMemorySize = 0x80000;

// What a started DSP puts on pipe 2: the number of structures, then the DSP DRAM address of each
// (3dbrew "DSP:ReadPipeIfPossible", https://www.3dbrew.org/wiki/DSP:ReadPipeIfPossible,
// channel 2). 3dbrew "DSP Memory Region"
// (https://www.3dbrew.org/wiki/DSP_Memory_Region) names the 15 structures and their order, but
// says the addresses and the length vary by firmware and gives no addresses.
// ASSUMPTION: this fixed table of 15 addresses is our layout; each address is relative to the
// DSP's first 0x8000-byte area (0x1FF50000 after ConvertProcessAddressFromDspDram), and the game
// adds 0x10000 for the second area; flips if a DSP firmware or the game shows other addresses
// or lengths.
constexpr uint16_t kPipeAnswer[16] = {15,     0x8000, 0x8002, 0x8902, 0x8992, 0x8B12,
                                      0x8B70, 0x93B0, 0x94F0, 0x9EF0, 0xA6D0, 0xA800,
                                      0xACCC, 0xB198, 0xB664, 0xBB30};
uint32_t g_pipe_left = 0;      // bytes of kPipeAnswer not read yet (its tail)
bool g_pipe_written = false;   // WriteProcessPipe's start-up answer was sent
bool g_signal_due = false;     // the next SetSemaphore 0x4000 signals the pipe event
// The DSP is asleep after pipe state 3 and before wake state 2. g_reply: the DSP's reply
// register 0 holds a value not read yet (RecvDataIsReady, RecvData); the only one is the 1 that
// answers the sleep request.
bool g_asleep = false;
bool g_reply = false;
bool g_memory = false;   // DSP memory is mapped (dsp_memory_map): from the first LoadComponent on

void dsp_memory_map() {
  if (!guest_range_free(kDspMemory, kDspMemorySize)) hle_stop("DSP memory is mapped already");
  void* mapped = mmap(reinterpret_cast<void*>(kDspMemory), kDspMemorySize,
                      PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
  if (reinterpret_cast<uint32_t>(mapped) != kDspMemory) hle_stop("DSP memory mmap failed");
  guest_range_add(kDspMemory, kDspMemorySize, true, kMemoryPermissionRW, kMemoryStatePrivate);
  g_memory = true;
}

// ---- The voice protocol and mixer -----------------------------------------------------------
// 3dbrew "DSP Memory Region" (https://www.3dbrew.org/wiki/DSP_Memory_Region, listed in
// docs/reference/SOURCES.md): two 0x8000-byte areas the DSP alternates between, "The frame with
// the higher count is the current region"; 24 inputs, each with a 192-byte input configuration
// and a 12-byte input status; 160 samples per audio frame. DSP address a lies at
// area + (a - 0x8000) * 2, using kPipeAnswer's layout above.
constexpr uint32_t kArea[2] = {0x1FF50000, 0x1FF70000};
constexpr uint32_t kConfigs = (0x8002 - 0x8000) * 2, kConfigSize = 0xC0;
constexpr uint32_t kStatuses = (0x8902 - 0x8000) * 2, kStatusSize = 0xC;
constexpr uint32_t kCoefficients = (0x8992 - 0x8000) * 2, kCoefficientSize = 0x20;
constexpr uint32_t kDspStatus = (0x8B70 - 0x8000) * 2;
constexpr uint32_t kInputs = 24;
constexpr uint32_t kFrameSamples = 160;

// The dirty flags at configuration +0: a plain 32-bit word, not halfword-swapped. The saved page
// names the fields but gives no masks.
// ASSUMPTION: the masks below and their fields are our layout; a setter ORs its mask into the
// word, unknown bits stop, the embedded pair and all three gain bits must be set together, and
// the DSP clears the dirty word and queue bitmap after applying them; flips if a saved page or
// the game shows another mask or word order.
constexpr uint32_t kDirtyCoefficients = 1u << 2;
constexpr uint32_t kDirtyUpdate = 1u << 3;     // +176, +188 bit 1 and +190 of the playing buffer
constexpr uint32_t kDirtyFlush = 1u << 4;      // no field: the queued buffers
constexpr uint32_t kDirtyActive = 1u << 16;
constexpr uint32_t kDirtyInterpolation = 1u << 17;
constexpr uint32_t kDirtyRate = 1u << 18;
constexpr uint32_t kDirtyQueue = 1u << 19;
constexpr uint32_t kDirtyFilterEnable = 1u << 22;
constexpr uint32_t kDirtySimpleFilter = 1u << 23;
constexpr uint32_t kDirtyBiquadFilter = 1u << 24;
constexpr uint32_t kDirtyGains = 7u << 25;
constexpr uint32_t kDirtySync = 1u << 28;
constexpr uint32_t kDirtyReset = 1u << 29;
constexpr uint32_t kDirtyEmbedded = (1u << 21) | (1u << 30);
constexpr uint32_t kDirtyKnown = kDirtyCoefficients | kDirtyUpdate | kDirtyFlush | kDirtyActive |
                                 kDirtyInterpolation | kDirtyRate | kDirtyQueue |
                                 kDirtyFilterEnable | kDirtySimpleFilter | kDirtyBiquadFilter |
                                 kDirtyGains | kDirtySync | kDirtyReset | kDirtyEmbedded;

struct DspBuffer {
  uint32_t address, samples;   // physical address, sample count (page: Buffer +0, +4)
  uint8_t adpcm[6];            // the page's AdpcmData (Buffer +8)
  bool adpcm_given;            // embedded +188 bit 0, queued +14
  bool looping;                // embedded +188 bit 1, queued +15
  uint16_t id;
  bool pending;                // queued, not yet played
};

struct DspInput {
  // The configuration fields as last applied (3dbrew "DSP Memory Region", Input Config).
  uint8_t active = 0;
  uint16_t sync = 0;
  float rate = 0;
  uint8_t interpolation = 0, polyphase = 0;
  uint16_t filter_enable = 0, format = 0, embedded_flags = 0;
  uint8_t simple_filter[4] = {}, biquad_filter[10] = {}, coefficients[kCoefficientSize] = {};
  float gains[12] = {};
  DspBuffer queue[4] = {};
  // What the DSP plays: the buffer, the position in it (16 fraction bits), what it reports.
  DspBuffer playing = {};
  bool has_buffer = false;
  uint64_t position = 0;
  uint16_t buffer_id = 0;
  bool buffer_id_dirty = false;
  // The mixer's decoder: the samples of the playing buffer are decoded in order; cur is sample
  // `decoded` of it, prev the one before it (across a buffer's end the last of the previous
  // buffer; 0 at a new list), data is the buffer's virtual address once checked; a change of
  // the sample count clears it so the new range is checked again.
  int64_t decoded = -1;
  int32_t cur = 0, prev = 0;
  int32_t hist1 = 0, hist2 = 0;   // the ADPCM decoder's y[n-1], y[n-2]
  const uint8_t* data = nullptr;
  // The filters' histories: the simple filter's y[n-1]; the biquad's x[n-1], x[n-2], y[n-1],
  // y[n-2].
  int32_t simple_y1 = 0;
  int32_t biquad_x1 = 0, biquad_x2 = 0, biquad_y1 = 0, biquad_y2 = 0;
};
DspInput g_inputs[kInputs];

// ASSUMPTION: the physical address and sample count of a buffer, the embedded play position,
// and the status position have their 16-bit halfwords swapped relative to host order (the dirty
// word is plain); flips if a saved page or the game shows them unswapped.
uint32_t dsp_swapped(const uint8_t* p) {
  uint32_t v;
  memcpy(&v, p, 4);
  return (v >> 16) | (v << 16);
}

void dsp_buffer_read(DspBuffer* b, const uint8_t* p) {   // the page's Buffer, 20 bytes
  b->address = dsp_swapped(p);
  b->samples = dsp_swapped(p + 4);
  memcpy(b->adpcm, p + 8, 6);
  b->adpcm_given = p[14] != 0;   // the page: +14 "ADPCM data dirty?"
  b->looping = p[15] != 0;
  memcpy(&b->id, p + 16, 2);
  b->pending = true;
}

// ---- The mixer ------------------------------------------------------------------------------
// Each audio frame every enabled input is decoded, resampled by its rate, weighted by its mix-0
// gains and summed into one stereo frame of 160 samples, which the master volume scales and
// which saturates to s16.
//
// The buffer format (3dbrew "DSP Memory Region", "Format"): bits 0-1 channels (0, 1, 3 mono;
// 2 stereo), bits 2-3 codec (0 PCM8, 1 PCM16, 2 ADPCM), bit 5 Fade. Mono PCM8, PCM16 and ADPCM
// are mixed; everything else stops by name.
constexpr uint16_t kCodecPcm8 = 0, kCodecPcm16 = 1, kCodecAdpcm = 2;
uint16_t dsp_codec(const DspInput& in) { return (in.format >> 2) & 3; }

// The physical FCRAM range the game's buffer addresses lie in (3dbrew "Memory layout",
// https://www.3dbrew.org/wiki/Memory_layout, listed in docs/reference/SOURCES.md: FCRAM at
// 0x20000000, 0x08000000 bytes), mapped onto this title's LINEAR range 0x30000000-0x38000000
// (docs/titles/msr.md sections 4 and 8; kernel release 0x0234 and 3dbrew "Memory Management",
// https://www.3dbrew.org/wiki/Memory_Management). runtime/pica/replay/replay.cpp maps a
// virtual address to linear - 0x30000000 + 0x20000000, so the inverse is below.
constexpr uint32_t kFcram = 0x20000000, kFcramSize = 0x08000000;
constexpr uint32_t kFcramLinear = 0x30000000;

// The bytes a buffer of n samples takes.
// ASSUMPTION: PCM8 is one byte per sample, PCM16 two little-endian bytes, and DSP ADPCM 8-byte
// frames of 14 samples ((samples + 13) / 14 * 8 bytes); flips if a saved page or a recording
// shows another sample size or frame length.
uint64_t dsp_buffer_bytes(uint16_t codec, uint32_t samples) {
  if (codec == kCodecPcm8) return samples;
  if (codec == kCodecPcm16) return uint64_t(samples) * 2;
  return (uint64_t(samples) + 13) / 14 * 8;
}

// A buffer starts playing at its sample 0: nothing of it is decoded yet. 3dbrew "DSP Memory
// Region" gives AdpcmData's y[n-1] and y[n-2] at +2 and +4, and the "ADPCM updated?" flag
// (+188 bit 0 embedded, +14 queued).
// ASSUMPTION: with ADPCM data given the decoder history is that y[n-1], y[n-2]; without it the
// history runs on from the samples before; flips if a saved page or a recording shows another
// reset rule.
void dsp_buffer_begin(DspInput& in) {
  in.decoded = -1;
  in.data = nullptr;
  if (dsp_codec(in) == kCodecAdpcm && in.playing.adpcm_given) {
    int16_t y1, y2;
    memcpy(&y1, in.playing.adpcm + 2, 2);
    memcpy(&y2, in.playing.adpcm + 4, 2);
    in.hist1 = y1;
    in.hist2 = y2;
  }
}

// The next sample of the playing buffer, in order (sample decoded + 1).
int32_t dsp_decode_next(DspInput& in, uint32_t i) {
  const uint16_t codec = dsp_codec(in);
  if (in.data == nullptr) {   // checked per buffer start or count update: whole buffer is memory
    const uint32_t a = in.playing.address;
    const uint64_t bytes = dsp_buffer_bytes(codec, in.playing.samples);
    if (a < kFcram || a - kFcram >= kFcramSize ||
        bytes > uint64_t(kFcramSize - (a - kFcram)) ||
        !guest_range_ok(a - kFcram + kFcramLinear, uint32_t(bytes)))
      hle_stop("DSP input %u: buffer at physical 0x%08x of %u samples is not in guest memory",
               unsigned(i), unsigned(a), unsigned(in.playing.samples));
    in.data = reinterpret_cast<const uint8_t*>(a - kFcram + kFcramLinear);
  }
  const uint32_t n = uint32_t(in.decoded + 1);
  if (codec == kCodecPcm8) {
    // ASSUMPTION: a PCM8 sample is the signed byte scaled to s16 by 256; flips if a recording
    // shows another scale.
    return int32_t(int8_t(in.data[n])) * 256;
  }
  if (codec == kCodecPcm16) {
    int16_t v;
    memcpy(&v, in.data + 2 * n, 2);   // little-endian like the CPU
    return v;
  }
  // 3dbrew "DSP Memory Region", "Input ADPCM coefficients": s5.11[16], 32 bytes per input.
  // ASSUMPTION: DSP ADPCM uses 8-byte frames of 14 samples: the header's low 4 bits are a scale
  // exponent and its high 4 bits a coefficient-pair index (8 pairs, two signed s5.11 values at
  // coefficient bytes index*4); scale = 1 << (header & 0xF); each byte holds two signed 4-bit
  // nibbles high first; sample = clamp((signed_nibble * scale * 2048 + 1024 + c1 * hist1 +
  // c2 * hist2) >> 11), then hist2 = hist1 and hist1 = sample; flips if a saved page or a
  // recording shows another rule. 64-bit sums: two s16 products can pass 2^31.
  const uint8_t* frame = in.data + (n / 14) * 8;
  const uint32_t k = n % 14;
  const uint32_t header = frame[0], index = header >> 4;
  if (index >= 8)
    hle_stop("DSP input %u: ADPCM frame header 0x%02x names coefficient pair %u", unsigned(i),
             unsigned(header), unsigned(index));
  const uint32_t byte = frame[1 + k / 2];
  const int32_t nibble = int32_t((k % 2 == 0 ? byte >> 4 : byte) & 0xF);
  const int32_t signed_nibble = nibble >= 8 ? nibble - 16 : nibble;
  int16_t c1, c2;
  memcpy(&c1, in.coefficients + index * 4, 2);
  memcpy(&c2, in.coefficients + index * 4 + 2, 2);
  int64_t v = (int64_t(signed_nibble) * (int64_t(1) << (header & 0xF)) * 2048 + 1024 +
               int64_t(c1) * in.hist1 + int64_t(c2) * in.hist2) >> 11;
  if (v < -32768) v = -32768;
  if (v > 32767) v = 32767;
  in.hist2 = in.hist1;
  in.hist1 = int32_t(v);
  return int32_t(v);
}

// Decode on to sample n of the playing buffer (n < its sample count).
void dsp_decode_to(DspInput& in, uint32_t i, uint32_t n) {
  while (in.decoded < int64_t(n)) {
    in.prev = in.cur;
    in.cur = dsp_decode_next(in, i);
    ++in.decoded;
  }
}

// ---- The filters -----------------------------------------------------------------------------
// 3dbrew "DSP Memory Region": input config +58 "bit[0]: Simple Filter enabled, bit[1]:
// Biquadratic Filter enabled"; +60 the Simple Filter, "One pole normalized recursive linear
// filter", two s1.15: +0 b0, +2 "a1 (negated)"; +64 the Biquad Filter, "Two poles two zeros
// normalized recursive linear filter", five s2.14: +0 "a2 (negated)", +2 "a1 (negated)", +4 b2,
// +6 b1, +8 b0.
// ASSUMPTION: the normalized filters are y[n] = b0*x[n] + a1n*y[n-1] for the one pole and
// y[n] = b0*x[n] + b1*x[n-1] + b2*x[n-2] + a1n*y[n-1] + a2n*y[n-2] for the biquad (the stored
// a1/a2 are negated, so they are added); flips if a saved page or a recording shows another
// equation or sign.
// ASSUMPTION: the filters run on the resampled samples (the output rate, after interpolation,
// before the gains), in integer arithmetic: the products are summed exactly, shifted right
// arithmetically by the fraction bits 15 for the simple filter and 14 for the biquad, which
// rounds toward minus infinity, and saturated to s16, which is also the history kept; flips if
// a recording of Azahar's sound at the same moment differs by more than that rounding.
// ASSUMPTION: with both enabled the simple filter runs first, then the biquad; flips if such a
// recording shows the other order (only rounding tells them apart).
// ASSUMPTION: the histories are zero when a voice starts (a new embedded buffer, the reset
// flag) and are kept otherwise, also while a filter is disabled or its coefficients change;
// flips if such a recording shows a click or decay the rule does not make.
void dsp_filter_clear(DspInput& in) {
  in.simple_y1 = in.biquad_x1 = in.biquad_x2 = in.biquad_y1 = in.biquad_y2 = 0;
}

int32_t dsp_sat16(int64_t v) { return v < -32768 ? -32768 : v > 32767 ? 32767 : int32_t(v); }

int32_t dsp_filter(DspInput& in, int32_t x) {
  if (in.filter_enable & 1) {
    int16_t b0, a1n;
    memcpy(&b0, in.simple_filter, 2);
    memcpy(&a1n, in.simple_filter + 2, 2);
    x = dsp_sat16((int64_t(b0) * x + int64_t(a1n) * in.simple_y1) >> 15);
    in.simple_y1 = x;
  }
  if (in.filter_enable & 2) {
    int16_t a2n, a1n, b2, b1, b0;
    memcpy(&a2n, in.biquad_filter, 2);
    memcpy(&a1n, in.biquad_filter + 2, 2);
    memcpy(&b2, in.biquad_filter + 4, 2);
    memcpy(&b1, in.biquad_filter + 6, 2);
    memcpy(&b0, in.biquad_filter + 8, 2);
    const int32_t y = dsp_sat16((int64_t(b0) * x + int64_t(b1) * in.biquad_x1 +
                                 int64_t(b2) * in.biquad_x2 + int64_t(a1n) * in.biquad_y1 +
                                 int64_t(a2n) * in.biquad_y2) >> 14);
    in.biquad_x2 = in.biquad_x1;
    in.biquad_x1 = x;
    in.biquad_y2 = in.biquad_y1;
    in.biquad_y1 = y;
    x = y;
  }
  return x;
}

bool dsp_input_next(DspInput& in, uint32_t i, uint32_t* turns, bool forced_end);

// Apply the fields one input's dirty flags name, then clear the flags and the queue's bitmap.
void dsp_input_apply(uint32_t i, uint8_t* c, const uint8_t* coefficients) {
  DspInput& in = g_inputs[i];
  uint32_t dirty;
  memcpy(&dirty, c, 4);
  if (dirty == 0) return;
  if ((dirty & ~kDirtyKnown) != 0)
    hle_stop("DSP input %u: dirty flags 0x%08x name no field the game's setters write",
             unsigned(i), unsigned(dirty & ~kDirtyKnown));
  if ((dirty & kDirtyEmbedded) != 0 && (dirty & kDirtyEmbedded) != kDirtyEmbedded)
    hle_stop("DSP input %u: embedded-buffer dirty flags 0x%08x, not both", unsigned(i),
             unsigned(dirty & kDirtyEmbedded));
  if ((dirty & kDirtyGains) != 0 && (dirty & kDirtyGains) != kDirtyGains)
    hle_stop("DSP input %u: gain dirty flags 0x%08x, not all three", unsigned(i),
             unsigned(dirty & kDirtyGains));
  // The order within one dirty word: the reset bit and flush (bit 4) before the embedded buffer
  // (bits 21 and 30), and the embedded buffer before the queue (bit 19), so that "flush, then
  // set the first buffer" in one word plays the new buffer.
  // ASSUMPTION: the reset dirty bit forgets the playing buffer, its queued entries and the
  // filter histories without changing the other fields; flips if a saved page or the game shows
  // a different reset.
  if (dirty & kDirtyReset) {
    in.has_buffer = false;
    in.position = 0;
    for (DspBuffer& q : in.queue) q.pending = false;
    dsp_filter_clear(in);
  }
  // ASSUMPTION: bit 4 drops the queued buffers and keeps the playing one; flips if the game's
  // sound after a voice stop plays a dropped buffer, or a recording shows the playing buffer cut
  // at once.
  if (dirty & kDirtyFlush) {
    for (DspBuffer& q : in.queue) q.pending = false;
  }
  if (dirty & kDirtyCoefficients) memcpy(in.coefficients, coefficients, kCoefficientSize);
  if (dirty & kDirtyEmbedded) {   // +164 position, +172 address, +176 count, +180..+190
    const uint32_t start = dsp_swapped(c + 164);
    // ASSUMPTION: an embedded buffer always starts at sample 0; any other play position stops;
    // flips if the game starts an embedded buffer at another sample.
    if (start != 0)
      hle_stop("DSP input %u: embedded buffer starts at sample %u", unsigned(i),
               unsigned(start));
    in.playing.address = dsp_swapped(c + 172);
    in.playing.samples = dsp_swapped(c + 176);
    memcpy(&in.format, c + 180, 2);
    memcpy(in.playing.adpcm, c + 182, 6);
    memcpy(&in.embedded_flags, c + 188, 2);
    in.playing.looping = (in.embedded_flags & 2) != 0;   // the page: bit[1] "Is looping?"
    in.playing.adpcm_given = (in.embedded_flags & 1) != 0;   // bit[0] "ADPCM updated?"
    memcpy(&in.playing.id, c + 190, 2);
    in.playing.pending = false;
    if (in.playing.samples == 0)
      hle_stop("DSP input %u: embedded buffer of 0 samples", unsigned(i));
    in.has_buffer = true;
    in.position = 0;
    in.cur = in.prev = in.hist1 = in.hist2 = 0;   // a new list: no sample history
    dsp_filter_clear(in);                         // nor of its filters
    dsp_buffer_begin(in);
    in.buffer_id = in.playing.id;   // the first buffer: no buffer-id flag (the page)
    for (DspBuffer& q : in.queue) q.pending = false;   // a new embedded buffer starts a new list
  }
  // ASSUMPTION: bit 3 updates the playing buffer only when +190 equals its id, taking the sample
  // count at +176 and the looping flag at +188 bit 1 as the game's setter writes them; flips if
  // a recording shows the old length or loop kept.
  // ASSUMPTION: a new sample count at or below the current play position ends the playing
  // buffer at once, even when looping; the pending queue follows as at any buffer end, from
  // sample 0; flips if a recording shows the buffer wrapping at the new count, ending later, or
  // the queue dropped.
  if (dirty & kDirtyUpdate) {
    uint16_t id, flags;
    memcpy(&id, c + 190, 2);
    memcpy(&flags, c + 188, 2);
    const uint32_t samples = dsp_swapped(c + 176);
    if (in.has_buffer && id == in.playing.id) {
      if (in.playing.samples != samples) {
        in.playing.samples = samples;
        in.data = nullptr;   // a new range: check it at the next sample, as at a buffer start
      }
      in.playing.looping = (flags & 2) != 0;
      in.embedded_flags = uint16_t((in.embedded_flags & ~2u) | (flags & 2));
      if ((in.position >> 16) >= samples) {
        in.position = uint64_t(samples) << 16;   // end at the new count, not the old excess
        uint32_t turns = 0;
        dsp_input_next(in, i, &turns, true);   // end now without looping; the queue follows
      }
    }
  }
  if (dirty & kDirtyQueue) {      // +74 the bitmap of new entries, +76 + 20 j the entries
    uint16_t bitmap;
    memcpy(&bitmap, c + 74, 2);
    if (bitmap == 0 || bitmap > 0xF)
      hle_stop("DSP input %u: buffer queue bitmap 0x%x", unsigned(i), unsigned(bitmap));
    for (uint32_t j = 0; j < 4; ++j)
      if (bitmap & (1u << j)) {
        dsp_buffer_read(&in.queue[j], c + 76 + 20 * j);
        if (in.queue[j].samples == 0)
          hle_stop("DSP input %u: queued buffer of 0 samples", unsigned(i));
      }
    memset(c + 74, 0, 2);
  }
  if (dirty & kDirtyRate) memcpy(&in.rate, c + 52, 4);
  if (dirty & kDirtyInterpolation) {
    in.interpolation = c[56];
    in.polyphase = c[57];
  }
  if (dirty & kDirtyFilterEnable) memcpy(&in.filter_enable, c + 58, 2);
  if (dirty & kDirtySimpleFilter) memcpy(in.simple_filter, c + 60, 4);
  if (dirty & kDirtyBiquadFilter) memcpy(in.biquad_filter, c + 64, 10);
  if (dirty & kDirtyGains) memcpy(in.gains, c + 4, 48);
  if (dirty & kDirtySync) memcpy(&in.sync, c + 162, 2);
  // ASSUMPTION: only the low byte of the page's u16 Is Active field at +160 is used; flips if
  // the game sets its high byte.
  if (dirty & kDirtyActive) in.active = c[160];
  memset(c, 0, 4);
}

// Past the playing buffer's end, move on.
// ASSUMPTION: a looping buffer restarts without setting the buffer-id flag; otherwise the
// pending queue buffer whose id is next after the playing id (mod 2^16) plays and sets the
// buffer-id flag, else the input ends and reports position 0; the buffer left is decoded to its
// last sample first so the next follows on; forced_end ends the first buffer without looping
// (bit 3's shortened count); at most 64 buffer ends in one frame or the run stops by name;
// flips if a saved page or a recording shows another order or history.
bool dsp_input_next(DspInput& in, uint32_t i, uint32_t* turns, bool forced_end) {
  bool no_loop = forced_end;
  while ((in.position >> 16) >= in.playing.samples) {
    if (*turns == 64) hle_stop("DSP input %u: 64 buffer ends in one audio frame", unsigned(i));
    ++*turns;
    if (in.playing.samples != 0) dsp_decode_to(in, i, in.playing.samples - 1);
    in.position -= uint64_t(in.playing.samples) << 16;
    const bool skip_loop = no_loop;
    no_loop = false;
    if (in.playing.looping && !skip_loop) {
      dsp_buffer_begin(in);
      continue;
    }
    DspBuffer* next = nullptr;
    for (DspBuffer& q : in.queue)   // the lowest id after the one playing, modulo 2^16
      if (q.pending && (next == nullptr || uint16_t(q.id - in.playing.id) <
                                               uint16_t(next->id - in.playing.id)))
        next = &q;
    if (next == nullptr) {
      in.has_buffer = false;
      // ASSUMPTION: the last buffer ends with a one-frame change to id zero.
      // In the #345 replay the game reuses voices only with both the flag and zero.
      // Revisit if a reference run reports a different end-of-list status.
      in.buffer_id = 0;
      in.buffer_id_dirty = true;
      in.position = 0;
      return false;
    }
    next->pending = false;
    in.playing = *next;
    in.buffer_id = next->id;
    in.buffer_id_dirty = true;   // "set to 1 when buffer (after the first) starts playing"
    dsp_buffer_begin(in);
  }
  return true;
}

// What the mixer does not do stops by name when an enabled input asks for it: a stereo buffer,
// an unnamed codec, fade (bit 5), any format bit above 5, a filter-enable bit the page does not
// name (bits 0 and 1 are the filters), an interpolation mode other than 0, or a mix-0 gain that
// is not a finite number.
// ASSUMPTION: format bit 4 is accepted and mixed as if clear (no saved page names it); flips
// if a saved page or the game shows another meaning.
// ASSUMPTION: interpolation mode 0 means linear interpolation; the polyphase select is kept
// but does not change it; other modes stop; flips if a saved page or a recording shows other
// modes.
void dsp_input_check(const DspInput& in, uint32_t i) {
  const uint16_t channels = in.format & 3, codec = dsp_codec(in);
  if (channels == 2 || codec == 3 || (in.format & ~0x1Fu) != 0)
    hle_stop("DSP input %u: buffer format 0x%04x (only mono PCM8, PCM16 and ADPCM are mixed)",
             unsigned(i), unsigned(in.format));
  if ((in.filter_enable & ~3u) != 0)
    hle_stop("DSP input %u: filter enable 0x%x (the page names bits 0 and 1 only)", unsigned(i),
             unsigned(in.filter_enable));
  if (in.interpolation != 0)
    hle_stop("DSP input %u: interpolation mode %u", unsigned(i), unsigned(in.interpolation));
  for (uint32_t k = 0; k < 4; ++k)
    if (!(in.gains[k] >= -1e30f && in.gains[k] <= 1e30f))   // NaN fails both
      hle_stop("DSP input %u: mix-0 gain %u is %g", unsigned(i), unsigned(k),
               double(in.gains[k]));
}

// One audio frame of an enabled input: 160 output samples.
// ASSUMPTION: the rate multiplier is finite and in 0..64; each frame moves the play position by
// d = trunc(rate * 160 * 65536) in 16-fraction-bit sample units, output sample k is taken at
// start + d * k / 160, and at position n + f it linearly interpolates from sample n - 1 to n by
// f; flips if a saved page or a recording shows another range, rounding or resampling.
// ASSUMPTION: the 12 gains are three sets of 4 in Left A, Right A, Left B, Right B order; mix 0
// left = gains[0] + gains[2], right = gains[1] + gains[3]; mixes 1 and 2 (gains 4-7 and 8-11)
// feed aux buses 0 and 1 while enabled; flips if a saved page or a recording shows another
// order. Aux bus samples are planar: bus k channel c is aux[k][c][0..159].
constexpr uint32_t kAuxChannels = 4;
bool g_aux_on[2] = {};
void dsp_input_play(uint32_t i, double* mix, double (*aux)[kAuxChannels][kFrameSamples]) {
  DspInput& in = g_inputs[i];
  if (!in.active || !in.has_buffer) return;
  if (!(in.rate >= 0.0f && in.rate <= 64.0f))   // NaN fails both
    hle_stop("DSP input %u: rate multiplier %g", unsigned(i), double(in.rate));
  dsp_input_check(in, i);
  const uint64_t d = uint64_t(double(in.rate) * kFrameSamples * 65536.0);
  const double left = double(in.gains[0]) + double(in.gains[2]);
  const double right = double(in.gains[1]) + double(in.gains[3]);
  double send[2][kAuxChannels] = {};
  for (uint32_t k = 0; k < 2; ++k) {
    if (!g_aux_on[k]) continue;
    for (uint32_t c = 0; c < kAuxChannels; ++c) {
      const float g = in.gains[4 + 4 * k + c];
      if (!(g >= -1e30f && g <= 1e30f))   // NaN fails both
        hle_stop("DSP input %u: mix-%u gain %u is %g", unsigned(i), unsigned(k + 1), unsigned(c),
                 double(g));
      send[k][c] = double(g);
    }
  }
  uint32_t turns = 0;
  uint64_t moved = 0;
  for (uint32_t k = 0; k <= kFrameSamples; ++k) {
    const uint64_t to = d * k / kFrameSamples;
    in.position += to - moved;
    moved = to;
    if (!dsp_input_next(in, i, &turns, false)) return;   // ended: rest of the frame is silent
    if (k == kFrameSamples) return;
    dsp_decode_to(in, i, uint32_t(in.position >> 16));
    const int64_t f = int64_t(in.position & 0xFFFF);
    const int32_t s = dsp_filter(in, in.prev + int32_t((int64_t(in.cur - in.prev) * f) >> 16));
    mix[2 * k] += double(s) * left;
    mix[2 * k + 1] += double(s) * right;
    for (uint32_t b = 0; b < 2; ++b)
      if (g_aux_on[b])
        for (uint32_t c = 0; c < kAuxChannels; ++c) aux[b][c][k] += double(s) * send[b][c];
  }
}

// The input status (3dbrew "DSP Memory Region", "Input status": 12 bytes, +0 Input Enabled?,
// +1 dirty flag for buffer id, +2 u16 sync count, +4 u32 position, +8 u16 buffer id). The
// position is stored halfwords swapped (dsp_swapped ASSUMPTION above).
// ASSUMPTION: the same status is written into both areas (the game reads one of them); flips
// if the game expects only the current area to change. The DSP status's +2 "Number of dropped
// frames" is written 0 in both areas: this mixer drops no frame.
void dsp_status_write() {
  for (uint32_t i = 0; i < kInputs; ++i) {
    const DspInput& in = g_inputs[i];
    uint8_t s[kStatusSize] = {};
    s[0] = in.active && in.has_buffer ? 1 : 0;               // "Input Enabled?"
    s[1] = in.buffer_id_dirty ? 1 : 0;                       // "Dirty flag for buffer id"
    memcpy(s + 2, &in.sync, 2);                              // "Sync count"
    const uint32_t pos = in.has_buffer ? uint32_t(in.position >> 16) : 0;
    const uint32_t swapped = (pos >> 16) | (pos << 16);
    memcpy(s + 4, &swapped, 4);                              // "Position (number of samples)"
    memcpy(s + 8, &in.buffer_id, 2);                         // "Buffer id"
    for (uint32_t a : kArea)
      memcpy(reinterpret_cast<void*>(a + kStatuses + i * kStatusSize), s, kStatusSize);
  }
  for (uint32_t a : kArea) memset(reinterpret_cast<void*>(a + kDspStatus + 2), 0, 2);
}

// Structure 5, the DSP configuration. 3dbrew "DSP Memory Region" has the section but does not
// give its layout.
// ASSUMPTION: this layout and the dirty-word masks below are our layout: bit 16 -> f32 master
// volume at +4; bit 26 -> u16 sound output mode at +22 (only stereo, 1, is mixed); bits 24, 25
// -> f32 aux volumes at +8, +12; bits 8, 9 -> u16 aux enables at +40, +42; bits 6, 7 -> u16
// aux front bypass at +36, +38 (anything but 0 stops, no saved page says what it does); bits
// 12, 13 -> a 52-byte effect block per bus at +84 (only its first two bytes may be nonzero;
// the DSP's own effects are not made); the DSP clears those known bits and leaves other bits
// alone; flips if a saved page or the game shows another layout or mask. Volumes are finite
// and in 0..64, checked when set.
constexpr uint32_t kDspConfig = (0x8B12 - 0x8000) * 2;
constexpr uint32_t kConfigDirtyMasterVolume = 1u << 16, kConfigDirtyOutputMode = 1u << 26;
float g_master_volume = 0;
bool g_master_volume_set = false;
float g_aux_volume[2] = {};
constexpr uint32_t kConfigDirtyAux = (3u << 6) | (3u << 8) | (3u << 12) | (3u << 24);

void dsp_config_apply(uint8_t* c) {
  uint32_t dirty;
  memcpy(&dirty, c, 4);
  if (dirty & kConfigDirtyMasterVolume) {
    memcpy(&g_master_volume, c + 4, 4);
    if (!(g_master_volume >= 0.0f && g_master_volume <= 64.0f))   // NaN fails both
      hle_stop("DSP master volume %g", double(g_master_volume));
    g_master_volume_set = true;
  }
  if (dirty & kConfigDirtyOutputMode) {
    uint16_t mode;
    memcpy(&mode, c + 22, 2);
    if (mode != 1)
      hle_stop("DSP output mode %u (only stereo is mixed)", unsigned(mode));
  }
  for (uint32_t k = 0; k < 2; ++k) {
    if (dirty & (1u << (24 + k))) {
      memcpy(&g_aux_volume[k], c + 8 + 4 * k, 4);
      if (!(g_aux_volume[k] >= 0.0f && g_aux_volume[k] <= 64.0f))   // NaN fails both
        hle_stop("DSP aux %u volume %g", unsigned(k), double(g_aux_volume[k]));
    }
    if (dirty & (1u << (8 + k))) {
      uint16_t on;
      memcpy(&on, c + 40 + 2 * k, 2);
      if (on > 1) hle_stop("DSP aux %u enable %u", unsigned(k), unsigned(on));
      g_aux_on[k] = on == 1;
    }
    if (dirty & (1u << (6 + k))) {
      uint16_t bypass;
      memcpy(&bypass, c + 36 + 2 * k, 2);
      if (bypass != 0)
        hle_stop("DSP aux %u front bypass %u (no page says what it does)", unsigned(k),
                 unsigned(bypass));
    }
    if (dirty & (1u << (12 + k))) {
      for (uint32_t b = 2; b < 52; ++b)
        if (c[84 + 52 * k + b] != 0)
          hle_stop("DSP aux %u effect block byte %u is 0x%02x (the DSP's effects are not made)",
                   unsigned(k), unsigned(b), unsigned(c[84 + 52 * k + b]));
    }
  }
  dirty &= ~(kConfigDirtyMasterVolume | kConfigDirtyOutputMode | kConfigDirtyAux);
  memcpy(c, &dirty, 4);
}

// The audio frame the mixer made: 160 stereo s16 samples, interleaved left, right.
int16_t g_frame_out[2 * kFrameSamples];

// Structure 8, "Intermediate mix samples" (3dbrew "DSP Memory Region"): 5120 bytes, PCM32,
// also serves an aux function for the ARM11 to apply custom effects. The page describes 160
// interleaved quadraphonic IntermediateSamples (Left A, Right A, Left B, Right B).
// ASSUMPTION: structure 8 here is planar: two buses of 4 channels of 160 s32, bus k channel c
// sample j at
// word 640*k + 160*c + j; each frame, for an enabled bus, the samples currently in structure 8
// of the current area are read as the game's effect output (left = channels 0 + 2, right =
// 1 + 3), added to mix 0 by the bus's volume before the master volume, and this frame's bus is
// written (truncated toward zero, saturated to s32) into structure 8 of the other area, one
// frame of latency; flips if a saved page or the game shows the interleaved layout or another
// order or timing.
constexpr uint32_t kIntermediate = (0x94F0 - 0x8000) * 2;
void dsp_aux_frame(uint32_t cur, const double (*aux)[kAuxChannels][kFrameSamples], double* mix) {
  const uint32_t next = cur == kArea[0] ? kArea[1] : kArea[0];
  for (uint32_t k = 0; k < 2; ++k) {
    if (!g_aux_on[k]) continue;
    const uint32_t at = k * kAuxChannels * kFrameSamples * 4;
    const uint8_t* back = reinterpret_cast<const uint8_t*>(cur + kIntermediate + at);
    uint8_t* out = reinterpret_cast<uint8_t*>(next + kIntermediate + at);
    for (uint32_t c = 0; c < kAuxChannels; ++c)
      for (uint32_t j = 0; j < kFrameSamples; ++j) {
        int32_t r;
        memcpy(&r, back + 4 * (c * kFrameSamples + j), 4);
        mix[2 * j + (c & 1)] += double(r) * double(g_aux_volume[k]);
        const double v = aux[k][c][j];
        const int32_t w = v >= 2147483647.0 ? int32_t(0x7FFFFFFF)
                          : v <= -2147483648.0 ? int32_t(-0x7FFFFFFF - 1)
                                               : int32_t(v);
        memcpy(out + 4 * (c * kFrameSamples + j), &w, 4);
      }
  }
}

// The sum of every input, scaled by the master volume and saturated to s16.
// ASSUMPTION: master scaling uses the f32 volume, saturates past 32767 or -32768, and
// truncates toward zero inside them; flips if a recording shows rounding or wrapping instead.
void dsp_output(const double* mix) {
  for (uint32_t j = 0; j < 2 * kFrameSamples; ++j) {
    const double v = mix[j] * double(g_master_volume);
    g_frame_out[j] = v >= 32767.0 ? int16_t(32767) : v <= -32768.0 ? int16_t(-32768) : int16_t(v);
  }
}

// One audio frame: read the two frame counts, apply the current area's configuration and inputs,
// mix and write the input status.
void dsp_voices_frame() {
  double mix[2 * kFrameSamples] = {};
  uint16_t count[2];
  for (uint32_t k = 0; k < 2; ++k) memcpy(&count[k], reinterpret_cast<void*>(kArea[k]), 2);
  // 3dbrew "DSP Memory Region", "Frame Count": the first region's count is even, the second's
  // odd, and the higher count names the current region.
  // ASSUMPTION: the counts wrap modulo 2^16 (the difference is compared as signed 16-bit);
  // equal counts mean no area has been written yet and give a silent frame without touching
  // configuration or status; flips if the game or a saved page shows another wrap or equal
  // case.
  if (count[0] == count[1]) {
    dsp_output(mix);
    return;
  }
  const uint32_t cur = int16_t(uint16_t(count[0] - count[1])) > 0 ? kArea[0] : kArea[1];
  dsp_config_apply(reinterpret_cast<uint8_t*>(cur + kDspConfig));
  static double aux[2][kAuxChannels][kFrameSamples];
  memset(aux, 0, sizeof aux);
  for (uint32_t i = 0; i < kInputs; ++i) {
    g_inputs[i].buffer_id_dirty = false;   // a buffer starting in this frame sets it again
    dsp_input_apply(i, reinterpret_cast<uint8_t*>(cur + kConfigs + i * kConfigSize),
                    reinterpret_cast<const uint8_t*>(cur + kCoefficients + i * kCoefficientSize));
    DspInput& in = g_inputs[i];
    // ASSUMPTION: a voice that plays before any master volume is set stops by name rather than
    // using a default; flips if the game plays one before setting the volume.
    if (in.active && in.has_buffer && !g_master_volume_set)
      hle_stop("DSP input %u plays before the master volume is set", unsigned(i));
    dsp_input_play(i, mix, aux);
  }
  dsp_aux_frame(cur, aux, mix);
  dsp_output(mix);
  dsp_status_write();
}

// --audio-out: a WAV file (RIFF PCM, 2 channels, 32728 Hz, 16 bits; then "data"), each audio
// frame appended as it is made. The two sizes in the header are rewritten after every frame,
// so the file is whole whenever the process ends. 32728 Hz: 3dbrew "Hardware"
// (https://www.3dbrew.org/wiki/Hardware, listed in docs/reference/SOURCES.md), "24ch 32728Hz
// sampling rates".
constexpr uint32_t kSampleRate = 32728;
int g_audio_fd = -1;
uint32_t g_audio_bytes = 0;

void dsp_audio_out_frame() {
  if (g_audio_fd < 0) return;
  constexpr uint32_t n = sizeof g_frame_out;
  if (g_audio_bytes > 0x7FFFFFFFu - n) hle_stop("--audio-out: the WAV file is full (2 GB)");
  g_audio_bytes += n;
  const uint32_t riff = 36 + g_audio_bytes;
  if (write(g_audio_fd, g_frame_out, n) != ssize_t(n) ||
      pwrite(g_audio_fd, &riff, 4, 4) != 4 || pwrite(g_audio_fd, &g_audio_bytes, 4, 40) != 4)
    hle_stop("--audio-out: writing the WAV file failed");
}

}  // namespace

// --- savestates (state.h) ---------------------------------------------------------------------
// Every global the audio frames and the commands carry from one call to the next: the flags, the
// pipe's tail, the two events (DSP's own references) as indices, the master and aux volumes,
// and the 24 inputs as the game last configured them, with what each plays and decodes. DSP
// memory itself is a writable range, stored with the memory; its being mapped is a flag here. Not
// stored: the frame just mixed (rewritten by every frame before it is read), a decoded buffer's
// address (found again from the playing buffer at its next sample, as at a buffer's start), and
// --audio-out's file (a loaded run writes its own from the load on).
namespace {
uint32_t f32_bits(float f) {
  uint32_t v;
  memcpy(&v, &f, 4);
  return v;
}
float bits_f32(uint32_t v) {
  float f;
  memcpy(&f, &v, 4);
  return f;
}
void buffer_save(const DspBuffer& b, uint32_t* w) {
  w[0] = b.address;
  w[1] = b.samples;
  uint8_t bytes[8];
  memcpy(bytes, b.adpcm, 6);
  bytes[6] = b.adpcm_given;
  bytes[7] = b.looping;
  memcpy(&w[2], bytes, 8);
  w[4] = b.id | uint32_t(b.pending) << 16;
}
void buffer_load(DspBuffer* b, const uint32_t* w) {
  b->address = w[0];
  b->samples = w[1];
  uint8_t bytes[8];
  memcpy(bytes, &w[2], 8);
  memcpy(b->adpcm, bytes, 6);
  b->adpcm_given = bytes[6] != 0;
  b->looping = bytes[7] != 0;
  b->id = uint16_t(w[4]);
  b->pending = (w[4] >> 16) != 0;
}
bool buffer_ok(const uint32_t* w) {   // flags 0/1; a buffer pending has samples (dsp_input_apply)
  uint8_t bytes[8];
  memcpy(bytes, &w[2], 8);
  return bytes[6] <= 1 && bytes[7] <= 1 && (w[4] >> 16) <= 1 && ((w[4] >> 16) == 0 || w[1] != 0);
}
bool volume_ok(uint32_t bits) {   // as dsp_config_apply admits: 0 to 64 (NaN fails)
  const float f = bits_f32(bits);
  return f >= 0.0f && f <= 64.0f;
}
}  // namespace

void dsp_state_account() {
  object_account(g_pipe_event);
  object_account(g_semaphore_event);
}

void dsp_state_save(StateDsp* s, StateDspInput* inputs) {
  *s = StateDsp{};
  s->loaded = g_loaded;
  s->memory = g_memory;
  s->pipe_event = state_index(g_pipe_event);
  s->semaphore_event = state_index(g_semaphore_event);
  s->pipe_left = g_pipe_left;
  s->pipe_written = g_pipe_written;
  s->signal_due = g_signal_due;
  s->asleep = g_asleep;
  s->reply = g_reply;
  s->master_volume = f32_bits(g_master_volume);
  s->master_volume_set = g_master_volume_set;
  for (uint32_t k = 0; k < 2; ++k) {
    s->aux_volume[k] = f32_bits(g_aux_volume[k]);
    s->aux_on[k] = g_aux_on[k];
  }
  for (uint32_t i = 0; i < kInputs; ++i) {
    const DspInput& in = g_inputs[i];
    StateDspInput& o = inputs[i];
    o = StateDspInput{};
    o.active = in.active;
    o.sync = in.sync;
    o.rate = f32_bits(in.rate);
    o.interpolation = in.interpolation;
    o.polyphase = in.polyphase;
    o.filter_enable = in.filter_enable;
    o.format = in.format;
    o.embedded_flags = in.embedded_flags;
    memcpy(o.simple_filter, in.simple_filter, 4);
    memcpy(o.biquad_filter, in.biquad_filter, 10);
    memcpy(o.coefficients, in.coefficients, kCoefficientSize);
    for (uint32_t k = 0; k < 12; ++k) o.gains[k] = f32_bits(in.gains[k]);
    for (uint32_t q = 0; q < 4; ++q) buffer_save(in.queue[q], o.buffers[q]);
    buffer_save(in.playing, o.buffers[4]);
    o.has_buffer = in.has_buffer;
    o.position_lo = uint32_t(in.position);
    o.position_hi = uint32_t(in.position >> 32);
    o.buffer_id = in.buffer_id;
    o.buffer_id_dirty = in.buffer_id_dirty;
    o.decoded_lo = uint32_t(uint64_t(in.decoded));
    o.decoded_hi = uint32_t(uint64_t(in.decoded) >> 32);
    const int32_t h[9] = {in.cur, in.prev, in.hist1, in.hist2, in.simple_y1,
                          in.biquad_x1, in.biquad_x2, in.biquad_y1, in.biquad_y2};
    memcpy(o.history, h, sizeof h);
  }
}

const char* dsp_state_check(const StateDsp& s, const StateDspInput* inputs, const StateObject* objects,
                            uint32_t n) {
  // The flags are bools; the pipe's tail at most kPipeAnswer; the semaphore event ONESHOT
  // (GetSemaphoreEventHandle); the volumes as dsp_config_apply admits them. An audio frame
  // reads DSP memory once the pipe is written, a load or the sleep needs it mapped: so any of
  // them needs the memory flag (and memory_state_made_check the range with it).
  bool ok = s.loaded <= 1 && s.memory <= 1 && s.pipe_written <= 1 && s.signal_due <= 1 &&
            s.asleep <= 1 && s.reply <= 1 && s.master_volume_set <= 1 && s.aux_on[0] <= 1 &&
            s.aux_on[1] <= 1 && s.pad == 0 && s.pipe_left <= sizeof kPipeAnswer &&
            (s.memory == 1 || (s.loaded == 0 && s.pipe_written == 0 && s.asleep == 0)) &&
            state_index_ok(s.pipe_event, objects, n, ObjKind::event) &&
            state_index_ok(s.semaphore_event, objects, n, ObjKind::event) &&
            (s.semaphore_event == kStateNone || objects[s.semaphore_event].a == kResetOneshot) &&
            volume_ok(s.master_volume) && volume_ok(s.aux_volume[0]) && volume_ok(s.aux_volume[1]);
  if (!ok) return "the dsp::DSP record is malformed";
  for (uint32_t i = 0; i < kInputs; ++i) {
    const StateDspInput& o = inputs[i];
    // The game's fields as dsp_input_apply copies them (u8, u16); bools; every buffer well
    // formed; one playing has samples and a decoder inside it (dsp_decode_to: decoded < samples).
    const int64_t decoded = int64_t(uint64_t(o.decoded_lo) | uint64_t(o.decoded_hi) << 32);
    ok = o.active <= 0xFF && o.sync <= 0xFFFF && o.interpolation <= 0xFF && o.polyphase <= 0xFF &&
         o.filter_enable <= 0xFFFF && o.format <= 0xFFFF && o.embedded_flags <= 0xFFFF &&
         o.has_buffer <= 1 && o.buffer_id <= 0xFFFF && o.buffer_id_dirty <= 1 && o.pad[0] == 0 &&
         o.pad[1] == 0 && o.pad[2] == 0;
    for (uint32_t q = 0; ok && q < 5; ++q) ok = buffer_ok(o.buffers[q]);
    if (ok && o.has_buffer)
      ok = o.buffers[4][1] != 0 && decoded >= -1 && decoded < int64_t(o.buffers[4][1]);
    if (!ok) {
      static char why[64];
      snprintf(why, sizeof why, "the dsp::DSP input %u is malformed", unsigned(i));
      return why;
    }
  }
  return nullptr;
}

void dsp_state_load(const StateDsp& s, const StateDspInput* inputs, KObject* const* objects) {
  g_loaded = s.loaded != 0;
  g_memory = s.memory != 0;
  g_pipe_event = state_object(s.pipe_event, objects);
  g_semaphore_event = state_object(s.semaphore_event, objects);
  g_pipe_left = s.pipe_left;
  g_pipe_written = s.pipe_written != 0;
  g_signal_due = s.signal_due != 0;
  g_asleep = s.asleep != 0;
  g_reply = s.reply != 0;
  g_master_volume = bits_f32(s.master_volume);
  g_master_volume_set = s.master_volume_set != 0;
  for (uint32_t k = 0; k < 2; ++k) {
    g_aux_volume[k] = bits_f32(s.aux_volume[k]);
    g_aux_on[k] = s.aux_on[k] != 0;
  }
  for (uint32_t i = 0; i < kInputs; ++i) {
    const StateDspInput& o = inputs[i];
    DspInput& in = g_inputs[i];
    in = DspInput{};
    in.active = uint8_t(o.active);
    in.sync = uint16_t(o.sync);
    in.rate = bits_f32(o.rate);
    in.interpolation = uint8_t(o.interpolation);
    in.polyphase = uint8_t(o.polyphase);
    in.filter_enable = uint16_t(o.filter_enable);
    in.format = uint16_t(o.format);
    in.embedded_flags = uint16_t(o.embedded_flags);
    memcpy(in.simple_filter, o.simple_filter, 4);
    memcpy(in.biquad_filter, o.biquad_filter, 10);
    memcpy(in.coefficients, o.coefficients, kCoefficientSize);
    for (uint32_t k = 0; k < 12; ++k) in.gains[k] = bits_f32(o.gains[k]);
    for (uint32_t q = 0; q < 4; ++q) buffer_load(&in.queue[q], o.buffers[q]);
    buffer_load(&in.playing, o.buffers[4]);
    in.has_buffer = o.has_buffer != 0;
    in.position = uint64_t(o.position_lo) | uint64_t(o.position_hi) << 32;
    in.buffer_id = uint16_t(o.buffer_id);
    in.buffer_id_dirty = o.buffer_id_dirty != 0;
    in.decoded = int64_t(uint64_t(o.decoded_lo) | uint64_t(o.decoded_hi) << 32);
    int32_t h[9];
    memcpy(h, o.history, sizeof h);
    in.cur = h[0], in.prev = h[1], in.hist1 = h[2], in.hist2 = h[3], in.simple_y1 = h[4];
    in.biquad_x1 = h[5], in.biquad_x2 = h[6], in.biquad_y1 = h[7], in.biquad_y2 = h[8];
    in.data = nullptr;   // dsp_decode_next finds it again, and checks it, at the next sample
  }
}

bool dsp_state_memory(const StateDsp& s, uint32_t* addr, uint32_t* len) {
  *addr = kDspMemory;
  *len = kDspMemorySize;
  return s.memory != 0;
}

// The DSP's audio frame on the virtual clock. An interrupt-2 event "is signalled when data is
// available on the related pipe or when a related event occurs" (3dbrew "DSP:RegisterInterruptEvents",
// https://www.3dbrew.org/wiki/DSP:RegisterInterruptEvents); the DSP works in audio frames ("160
// samples per audio frame", 3dbrew "DSP Memory Region",
// https://www.3dbrew.org/wiki/DSP_Memory_Region), and the application finishes its writes "this
// audio frame" (3dbrew "DSP:GetSemaphoreEventHandle",
// https://www.3dbrew.org/wiki/DSP:GetSemaphoreEventHandle). No pipe data is queued. A DSP not yet
// started by the start-up pipe write runs no frames; the scheduler raises a frame on its grid
// (threads.cpp, idle_audio) with no guest thread running, so the sound thread has finished
// writing its area.
bool dsp_started() { return g_pipe_written && !g_asleep; }

KObject* dsp_audio_frame() {
  if (!g_pipe_written) return nullptr;
  capture_dsp_begin();
  dsp_voices_frame();
  dsp_audio_out_frame();
  capture_boundary_audio(g_frame_out);
  capture_dsp_end();
  return g_pipe_event;
}

bool dsp_audio_out_set(const char* path, const char** why) {
  if (g_audio_fd >= 0) {
    *why = "given twice";
    return false;
  }
  const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
  if (fd < 0) {
    *why = "cannot create the file";
    return false;
  }
  // RIFF header, the sizes 0 until the first frame (WAVE "fmt " chunk: PCM = 1, channels,
  // sample rate, byte rate, block align, bits per sample).
  uint8_t h[44] = {'R', 'I', 'F', 'F', 36, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ',
                   16, 0, 0, 0, 1, 0, 2, 0};
  const uint32_t rate = kSampleRate, byte_rate = kSampleRate * 4;
  memcpy(h + 24, &rate, 4);
  memcpy(h + 28, &byte_rate, 4);
  h[32] = 4;    // block align: 2 channels x 2 bytes
  h[34] = 16;   // bits per sample
  memcpy(h + 36, "data", 4);
  if (write(fd, h, sizeof h) != ssize_t(sizeof h)) {
    close(fd);
    *why = "cannot write the file";
    return false;
  }
  g_audio_fd = fd;
  return true;
}

void dsp_request(uint32_t* cmd) {
  switch (cmd[0]) {
    case 0x001100C2: {  // LoadComponent (3dbrew "DSP:LoadComponent",
                        // https://www.3dbrew.org/wiki/DSP:LoadComponent)
      // Word 1 the size, 2 the program mask, 3 the data mask (both "observed 0x00FF", u16: only
      // their low halfwords are compared here), 4 (size << 4) | 0xA, a mapped buffer the DSP
      // reads (3dbrew "IPC", https://www.3dbrew.org/wiki/IPC, Buffer Mapping Translation), 5 the
      // component.
      const uint32_t size = cmd[1], desc = cmd[4], addr = cmd[5];
      if (g_loaded || (g_pipe_written && !g_asleep)) hle_stop("LoadComponent twice");
      if ((cmd[2] & 0xFFFF) != 0xFF || (cmd[3] & 0xFFFF) != 0xFF || size == 0 ||
          size > 0x0FFFFFFF || desc != ((size << 4) | 0xA))
        hle_stop("LoadComponent size 0x%x masks 0x%x 0x%x descriptor 0x%08x", unsigned(size),
                 unsigned(cmd[2] & 0xFFFF), unsigned(cmd[3] & 0xFFFF), unsigned(desc));
      if (!guest_range_ok(addr, size))
        hle_stop("LoadComponent buffer 0x%08x+0x%x", unsigned(addr), unsigned(size));
      // The component is RSA-signed DSP firmware; it is not read or run here. "Loaded" = 1: the
      // page gives 0 = not loaded, 1 = loaded.
      g_loaded = true;
      if (!g_asleep) dsp_memory_map();   // a reload after the sleep's unload keeps it mapped
      cmd[0] = ipc_header(0x11, 2, 2);
      cmd[1] = 0;               // result
      cmd[2] = 1;               // component loaded
      cmd[3] = desc;            // the buffer descriptor and address come back (the page)
      cmd[4] = addr;
      return;
    }
    case 0x00120000:  // UnloadComponent (3dbrew "DSP:UnloadComponent",
                      // https://www.3dbrew.org/wiki/DSP:UnloadComponent)
      // No request words; reply word 1 the result. Only unloading a loaded, asleep DSP is
      // answered: the component counts as not loaded and the DSP stays asleep.
      // ASSUMPTION: DSP memory stays mapped and keeps its bytes across UnloadComponent and the
      // next LoadComponent; flips if a saved page or the game shows it unmapped or cleared.
      if (!g_loaded || !g_asleep) hle_stop("UnloadComponent while the DSP is not asleep");
      g_loaded = false;
      cmd[0] = ipc_header(0x12, 1, 0);
      cmd[1] = 0;               // result
      return;
    case 0x00150082: {  // RegisterInterruptEvents (3dbrew "DSP:RegisterInterruptEvents",
                        // https://www.3dbrew.org/wiki/DSP:RegisterInterruptEvents)
      // Word 1 the interrupt, 2 the channel, 3 the descriptor 0x0, 4 the event (0 unregisters).
      // "Interrupts with interupt=2 are related to pipes", channel 2 is AUDIO (3dbrew
      // "DSP:WriteProcessPipe", https://www.3dbrew.org/wiki/DSP:WriteProcessPipe). Handle 0 is
      // "unregister the event that was previous registered" (the page). Every other interrupt or
      // channel stops.
      if (cmd[1] == 2 && cmd[2] == 2 && cmd[3] == 0 && cmd[4] == 0) {
        if (g_pipe_event == nullptr) hle_stop("RegisterInterruptEvents: unregister with none registered");
        object_release(g_pipe_event);
        g_pipe_event = nullptr;
        cmd[0] = ipc_header(0x15, 1, 0);
        cmd[1] = 0;             // result
        return;
      }
      KObject* event = handle_get(cmd[4], ObjKind::event);
      if (cmd[1] != 2 || cmd[2] != 2 || cmd[3] != 0 || event == nullptr)
        hle_stop("RegisterInterruptEvents interrupt %u channel %u handle 0x%08x",
                 unsigned(cmd[1]), unsigned(cmd[2]), unsigned(cmd[4]));
      if (g_pipe_event != nullptr) hle_stop("RegisterInterruptEvents twice");
      object_retain(event);
      g_pipe_event = event;
      cmd[0] = ipc_header(0x15, 1, 0);
      cmd[1] = 0;               // result
      return;
    }
    case 0x00160000: {  // GetSemaphoreEventHandle (3dbrew "DSP:GetSemaphoreEventHandle",
                        // https://www.3dbrew.org/wiki/DSP:GetSemaphoreEventHandle)
      // Reply words: result, "Zero" (descriptor 0x0, one handle, copied), event handle.
      // ASSUMPTION: the semaphore event starts clear and is ONESHOT; the page calls it a
      // semaphore event without its reset type; flips if a saved page or the game shows another
      // reset type.
      // ASSUMPTION: the DSP keeps its semaphore event across the sleep's unload and reload and
      // answers a new handle to it; flips if a DSP is seen to make a new one.
      if (g_semaphore_event != nullptr && !g_asleep) hle_stop("GetSemaphoreEventHandle twice");
      if (g_semaphore_event == nullptr) {
        g_semaphore_event = object_new(ObjKind::event);
        g_semaphore_event->a = kResetOneshot;   // clear, ONESHOT
        object_retain(g_semaphore_event);
      }
      cmd[0] = ipc_header(0x16, 1, 2);
      cmd[1] = 0;               // result
      cmd[2] = 0;               // the page's "Zero"
      cmd[3] = handle_open(g_semaphore_event);
      return;
    }
    case 0x00170040: {  // SetSemaphoreMask (3dbrew "DSP:SetSemaphoreMask",
                        // https://www.3dbrew.org/wiki/DSP:SetSemaphoreMask)
      // Word 1 the mask, a halfword (the page says "(halfword)"). No DSP reads the mask here.
      // ASSUMPTION: the mask the game sends is 0x2000; no saved page gives the mask values;
      // flips if the game sends another value or a saved page names the mask.
      if ((cmd[1] & 0xFFFF) != 0x2000)
        hle_stop("SetSemaphoreMask 0x%x", unsigned(cmd[1] & 0xFFFF));
      cmd[0] = ipc_header(0x17, 1, 0);
      cmd[1] = 0;               // result
      return;
    }
    case 0x000D0082: {  // WriteProcessPipe (3dbrew "DSP:WriteProcessPipe",
                        // https://www.3dbrew.org/wiki/DSP:WriteProcessPipe)
      // Word 1 the channel, 2 the size, 3 (size << 14) | 0x402, 4 the buffer. Channel 2 is
      // AUDIO; the page calls the first halfword "Unknown" and the second "Change DSP state"
      // without giving values.
      // ASSUMPTION: the first halfword is 0 for the start, 3 for sleep and 2 for wake; flips if
      // the game sends another value or a saved page gives other meanings.
      const uint32_t channel = cmd[1], size = cmd[2], desc = cmd[3], addr = cmd[4];
      if (channel != 2 || size != 4 || desc != ((4u << 14) | 0x402))
        hle_stop("WriteProcessPipe channel %u size %u descriptor 0x%08x", unsigned(channel),
                 unsigned(size), unsigned(desc));
      if (!guest_range_ok(addr, 4)) hle_stop("WriteProcessPipe buffer 0x%08x", unsigned(addr));
      uint16_t first;
      memcpy(&first, reinterpret_cast<const void*>(addr), 2);   // may be unaligned
      // The sleep puts a started DSP to sleep, signals its pipe event once and leaves 1 in reply
      // register 0 for RecvDataIsReady and RecvData. The wake is answered only while asleep and
      // after that reply was read; it clears the sleep and re-queues the pipe-2 answer for the
      // next SetSemaphore.
      // ASSUMPTION: a DSP answers a sleep request with 1 in reply register 0, readable at once;
      // flips if a DSP is seen to answer later or with another value.
      // ASSUMPTION: a sleeping DSP answers its wake-up as it answers its start (the same
      // structure addresses on pipe 2, the pipe event at the next SetSemaphore 0x4000) and keeps
      // its memory; flips if a DSP is seen to answer a wake-up otherwise.
      if (first == 3 && g_pipe_written && !g_asleep && !g_reply) {
        if (g_pipe_event == nullptr) hle_stop("WriteProcessPipe sleep with no pipe event registered");
        g_asleep = true;
        g_reply = true;
        threads_signal(g_pipe_event);
      } else if (first == 2 && g_asleep && !g_reply) {
        g_asleep = false;
        g_pipe_left = sizeof kPipeAnswer;
        g_signal_due = true;
      } else {
        if (first != 0) hle_stop("WriteProcessPipe first halfword 0x%x", unsigned(first));
        if (!g_loaded) hle_stop("WriteProcessPipe before LoadComponent");
        if (g_pipe_written) hle_stop("WriteProcessPipe twice");
        g_pipe_written = true;
        g_pipe_left = sizeof kPipeAnswer;
        g_signal_due = true;
      }
      cmd[0] = ipc_header(0xD, 1, 0);
      cmd[1] = 0;               // result
      return;
    }
    case 0x00070040: {  // SetSemaphore (3dbrew "DSP:SetSemaphore",
                        // https://www.3dbrew.org/wiki/DSP:SetSemaphore)
      // Word 1 the semaphore value, a u16 (the page). The first one after the start or a wake
      // needs a registered pipe event, signals it and clears the due flag; later ones signal
      // nothing.
      // The semaphore value is 0x4000: 3dbrew "DSP:WriteProcessPipe" Usage Notes
      // (https://www.3dbrew.org/wiki/DSP:WriteProcessPipe) says to call DSP:SetSemaphore with an
      // argument of 0x4000, then wait on the interrupt event.
      // ASSUMPTION: the game sends 0x4000; flips if the game sends another value.
      if ((cmd[1] & 0xFFFF) != 0x4000) hle_stop("SetSemaphore 0x%x", unsigned(cmd[1] & 0xFFFF));
      if (g_signal_due) {
        if (g_pipe_event == nullptr) hle_stop("SetSemaphore with no pipe event registered");
        g_signal_due = false;
        threads_signal(g_pipe_event);
      }
      cmd[0] = ipc_header(0x7, 1, 0);
      cmd[1] = 0;               // result
      return;
    }
    case 0x001000C0: {  // ReadPipeIfPossible (3dbrew "DSP:ReadPipeIfPossible",
                        // https://www.3dbrew.org/wiki/DSP:ReadPipeIfPossible)
      // Word 1 the channel, 2 the peer (0 = from DSP), 3 the size, a u16. At +0x100 the static
      // buffer descriptor (size << 14) | 2 and its address. Channel 2 returns the structure
      // addresses in the DSP Memory Region; what is queued is copied, at most the size.
      const uint32_t* buffer = cmd + 0x100 / 4;
      const uint32_t size = cmd[3] & 0xFFFF, addr = buffer[1];
      if (cmd[1] != 2 || cmd[2] != 0 || buffer[0] != ((size << 14) | 2))
        hle_stop("ReadPipeIfPossible channel %u peer %u size 0x%x descriptor 0x%08x",
                 unsigned(cmd[1]), unsigned(cmd[2]), unsigned(size), unsigned(buffer[0]));
      if (!guest_range_ok(addr, size))
        hle_stop("ReadPipeIfPossible buffer 0x%08x+0x%x", unsigned(addr), unsigned(size));
      if (!guest_range_writable(addr, size))   // the copy below would fault
        hle_stop("ReadPipeIfPossible buffer 0x%08x+0x%x: read-only memory", unsigned(addr),
                 unsigned(size));
      const uint32_t n = size < g_pipe_left ? size : g_pipe_left;
      const uint8_t* queued = reinterpret_cast<const uint8_t*>(kPipeAnswer);
      memcpy(reinterpret_cast<void*>(addr), queued + (sizeof kPipeAnswer - g_pipe_left), n);
      g_pipe_left -= n;
      cmd[0] = ipc_header(0x10, 2, 2);
      cmd[1] = 0;               // result
      cmd[2] = n;               // the actual read size
      cmd[3] = (n << 14) | 2;   // the static buffer descriptor and address (3dbrew "IPC")
      cmd[4] = addr;
      return;
    }
    case 0x00130082:    // FlushDataCache (3dbrew "DSP:FlushDataCache",
                        // https://www.3dbrew.org/wiki/DSP:FlushDataCache)
    case 0x00140082: {  // InvalidateDCache (3dbrew "DSP:InvalidateDCache",
                        // https://www.3dbrew.org/wiki/DSP:InvalidateDCache)
      // Word 1 the address, 2 the size, 3 "Value zero", 4 the KProcess handle; reply word 1 the
      // result. They call svcFlushProcessDataCache / svcInvalidateProcessDataCache on that
      // process. No data cache is modelled: the DSP here reads guest memory as it is, so there
      // is nothing to flush or invalidate. The pages require Flush's address to be within the
      // application GSP heap and Invalidate's within that heap or the DSP region.
      // This title's kernel release is 0x0234, so its LINEAR memory is 0x30000000-0x38000000
      // (docs/titles/msr.md sections 4 and 8; 3dbrew "Memory Management",
      // https://www.3dbrew.org/wiki/Memory_Management).
      // ASSUMPTION: every caller discards the result of either call, so any accepted range of
      // guest memory is answered 0 (Flush only in the linear heap, Invalidate anywhere in guest
      // memory); flips if a caller that reads the result is found.
      const bool flush = cmd[0] == 0x00130082;
      const uint32_t addr = cmd[1], size = cmd[2];
      constexpr uint32_t kLinearBase = 0x30000000, kLinearEnd = 0x38000000;
      // guest_range_ok holds only inside one region we mapped, and the linear heap ends at
      // kLinearEnd, so a buffer that starts in it also ends in it.
      if (cmd[3] != 0 || cmd[4] != kHandleCurrentProcess || size == 0 ||
          !guest_range_ok(addr, size) || (flush && (addr < kLinearBase || addr >= kLinearEnd)))
        hle_stop("DSP %s 0x%08x+0x%x word 3 0x%x process 0x%08x",
                 flush ? "FlushDataCache" : "InvalidateDCache", unsigned(addr), unsigned(size),
                 unsigned(cmd[3]), unsigned(cmd[4]));
      cmd[0] = ipc_header(flush ? 0x13 : 0x14, 1, 0);
      cmd[1] = 0;               // result
      return;
    }
    case 0x000C0040: {  // ConvertProcessAddressFromDspDram
                        // (3dbrew "DSP:ConvertProcessAddressFromDspDram",
                        // https://www.3dbrew.org/wiki/DSP:ConvertProcessAddressFromDspDram)
      // Word 1 a DSP address; reply word 2 "Typically (inaddr<<1)+0x1FF40000". Only the two
      // 0x8000-byte areas of 3dbrew "DSP Memory Region" are answered: DSP 0x8000-0xBFFF
      // (0x1FF50000) and 0x18000-0x1BFFF (0x1FF70000).
      const uint32_t a = cmd[1];
      if (!g_loaded || !((a >= 0x8000 && a < 0xC000) || (a >= 0x18000 && a < 0x1C000)))
        hle_stop("ConvertProcessAddressFromDspDram 0x%08x", unsigned(a));
      cmd[0] = ipc_header(0xC, 2, 0);
      cmd[1] = 0;               // result
      cmd[2] = (a << 1) + 0x1FF40000;
      return;
    }
    case 0x00020040:  // RecvDataIsReady (3dbrew "DSP:RecvDataIsReady",
                      // https://www.3dbrew.org/wiki/DSP:RecvDataIsReady)
      // Word 1 the register number; reply word 2 "Reply Register Update Flag (0 = not ready,
      // 1 = ready)". Only register 0 and only while a sleep reply is pending.
      if (cmd[1] != 0) hle_stop("RecvDataIsReady register %u", unsigned(cmd[1]));
      if (!g_reply) hle_stop("RecvDataIsReady with no reply of the DSP to come");
      cmd[0] = ipc_header(2, 2, 0);
      cmd[1] = 0;               // result
      cmd[2] = 1;               // ready
      return;
    case 0x00010040:  // RecvData (3dbrew "DSP:RecvData",
                      // https://www.3dbrew.org/wiki/DSP:RecvData)
      // Word 1 the register number; reply word 2 "u16, Register value". Only register 0 and only
      // while a sleep reply is pending; reading it clears the reply.
      if (cmd[1] != 0 || !g_reply) hle_stop("RecvData register %u", unsigned(cmd[1]));
      g_reply = false;
      cmd[0] = ipc_header(1, 2, 0);
      cmd[1] = 0;               // result
      cmd[2] = 1;               // the sleep's answer
      return;
    case 0x001F0000:  // GetHeadphoneStatus (3dbrew "DSP:GetHeadphoneStatus",
                      // https://www.3dbrew.org/wiki/DSP:GetHeadphoneStatus)
      // Reply word 2, u8: 0 = not inserted, non-zero = inserted (the page).
      // ASSUMPTION: headphones are not modelled, so the DSP answers 0 (not inserted) for every
      // request; flips if a replay or a saved page shows the game needs another answer.
      cmd[0] = ipc_header(0x1F, 2, 0);
      cmd[1] = 0;               // result
      cmd[2] = 0;               // not inserted
      return;
    default:
      hle_stop("service dsp::DSP command 0x%08x", unsigned(cmd[0]));
  }
}
