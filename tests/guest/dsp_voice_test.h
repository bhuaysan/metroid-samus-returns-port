// Shared setup for programs about the DSP's voice protocol: the program writes the input
// configurations by the field offsets of 3dbrew "DSP Memory Region"
// (https://www.3dbrew.org/wiki/DSP_Memory_Region) and sends audio frames as the sound thread
// does. Header only; every function is static inline. Synthetic: every value here is made up
// by the test.
#ifndef TESTS_GUEST_DSP_VOICE_TEST_H
#define TESTS_GUEST_DSP_VOICE_TEST_H
#include "dsp_test.h"
#include "transfer_test.h"

#define DV_AREA0 0x1FF50000u   // the two areas; structures at ipc_dsp.cpp's layout offsets
#define DV_AREA1 0x1FF70000u
#define DV_CONFIG(area, i) ((volatile uint8_t*)((area) + 0x4u + (i) * 0xC0u))
#define DV_STATUS(area, i) ((volatile uint8_t*)((area) + 0x1204u + (i) * 0xCu))
#define DV_DSP_STATUS(area) ((volatile uint8_t*)((area) + 0x16E0u))
#define DV_COEFF(area, i) ((volatile uint8_t*)((area) + 0x1324u + (i) * 0x20u))
// The DSP configuration (structure 5) and its master volume: the f32 at +4 under dirty bit 16,
// the layout ipc_dsp.cpp assumes.
#define DV_CONFIG5(area) ((volatile uint8_t*)((area) + 0x1624u))
#define DV_MASTER (1u << 16)
// Linear memory for the buffers (the mixer reads them): 0x300000 bytes at this title's LINEAR
// base 0x30000000, physical FCRAM 0x20000000 (docs/titles/msr.md sections 4 and 8), zero-filled;
// zeros decode as silence in every codec (ADPCM: header 0 is pair 0, whose coefficients are 0
// until set).
#define DV_LINEAR_SIZE 0x300000u

// The input dirty masks ipc_dsp.cpp assumes; a voice start sets the masks of dv_start below.
#define DV_COEFFS (1u << 2)
#define DV_UPDATE (1u << 3)      // bit 3: update the playing buffer
#define DV_FLUSH (1u << 4)       // bit 4: flush the queued buffers
#define DV_ACTIVE (1u << 16)
#define DV_INTERP (1u << 17)
#define DV_RATE (1u << 18)
#define DV_QUEUE (1u << 19)
#define DV_FILTER (1u << 22)
#define DV_GAINS (7u << 25)
#define DV_SYNC (1u << 28)
#define DV_RESET (1u << 29)
#define DV_EMBEDDED ((1u << 21) | (1u << 30))
#define DV_F32_1 0x3F800000u     // 1.0f: no floating point in these programs
#define DV_F32_HALF 0x3F000000u  // 0.5f

static uint32_t dv_event, dv_done;
static uint16_t dv_count = 5;     // the next frame count: odd in area 1, then alternating
static uint64_t dv_stack[256];

static inline uint32_t dv_area(void) { return (dv_count & 1u) ? DV_AREA1 : DV_AREA0; }
static inline void dv_w16(volatile uint8_t* p, uint16_t v) {
  p[0] = (uint8_t)v;
  p[1] = (uint8_t)(v >> 8);
}
static inline void dv_w32(volatile uint8_t* p, uint32_t v) {   // plain, as the dirty word
  dv_w16(p, (uint16_t)v);
  dv_w16(p + 2, (uint16_t)(v >> 16));
}
static inline void dv_w32s(volatile uint8_t* p, uint32_t v) {  // halfwords swapped (ror #16)
  dv_w32(p, (v >> 16) | (v << 16));
}
static inline uint16_t dv_r16(volatile const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static inline uint32_t dv_r32(volatile const uint8_t* p) {
  return (uint32_t)dv_r16(p) | ((uint32_t)dv_r16(p + 2) << 16);
}
static inline uint32_t dv_r32s(volatile const uint8_t* p) {
  const uint32_t v = dv_r32(p);
  return (v >> 16) | (v << 16);
}
static inline void dv_dirty(volatile uint8_t* c, uint32_t mask) { dv_w32(c, dv_r32(c) | mask); }
static inline void dv_master(uint32_t area, uint32_t volume_f32) {
  dv_w32(DV_CONFIG5(area) + 4, volume_f32);
  dv_dirty(DV_CONFIG5(area), DV_MASTER);
}

// The sound thread: wakes at each audio frame and tells main (so that main is not woken by the
// VBlank itself, threads.cpp idle_vblank).
static void dv_thread(uint32_t arg) {
  (void)arg;
  for (;;) {
    vb_wait(dv_event);
    struct Regs c = {{dv_event, 0, 0, 0, 0, 0}};
    svc_call(0x19, &c);                               // ClearEvent: STICKY
    struct Regs s = {{dv_done, 0, 0, 0, 0, 0}};
    svc_call(0x18, &s);                               // SignalEvent
  }
}

// dsp::DSP set up: the frame count 4 in area 0, the pipe write that starts the DSP,
// SetSemaphore; then the sound thread and the VBlank reader; and, for the mixer, the linear
// memory and a master volume of 1.0 in the area of the first frame.
static inline void dv_setup(void) {
  struct Regs l = {{0x10003, 0, 0, DV_LINEAR_SIZE, 3, 0}};   // ControlMemory: linear memory
  svc_call(0x01, &l);
  CHECK(l.r[0] == 0 && l.r[1] == 0x30000000u);
  vb_setup(&vb_relay, 0, 1);
  CHECK(vb_start_reader() == 0);
  const uint32_t dsp = dsp_ready(&dv_event);
  dsp_write_pipe(dsp, 2, 0);
  dv_w16((volatile uint8_t*)DV_AREA0, 4);
  dsp_set_semaphore(dsp, 0x4000);
  CHECK(vb_wait(dv_event) == 0);
  struct Regs c = {{dv_event, 0, 0, 0, 0, 0}};
  svc_call(0x19, &c);
  dv_done = gsp_new_event();
  struct Regs t = {{0x18, (uint32_t)dv_thread, 0, (uint32_t)(dv_stack + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &t);
  CHECK(t.r[0] == 0);
  dv_master(dv_area(), DV_F32_1);
}
// Send a frame: the count into the area written this frame, count + 1; then one audio frame
// passes.
static inline void dv_frame(void) {
  dv_w16((volatile uint8_t*)dv_area(), dv_count);
  dv_count = (uint16_t)(dv_count + 1);
  CHECK(vb_wait(dv_done) == 0);
}
// A voice start: embedded buffer (offset +164 position, +172 address, +176 samples, +180
// format, +188 flags, +190 id), rate (+52), sync count (+162), active (+160), into the area of
// this frame.
static inline void dv_start(uint32_t i, uint32_t samples, uint16_t id, int looping, uint32_t rate,
                            uint16_t sync) {
  volatile uint8_t* c = DV_CONFIG(dv_area(), i);
  dv_w32s(c + 172, 0x20100000u + i * 0x10000u);      // physical FCRAM, made up
  dv_w32s(c + 176, samples);
  dv_w16(c + 180, 9);                                 // mono ADPCM
  dv_w16(c + 188, looping ? 2 : 0);
  dv_w16(c + 190, id);
  dv_w32s(c + 164, 0);
  dv_w32(c + 52, rate);
  dv_w16(c + 162, sync);
  c[160] = 1;
  dv_dirty(c, DV_EMBEDDED | DV_RATE | DV_SYNC | DV_ACTIVE);
}
// A queued buffer in slot j (+76 + 20 j, bitmap at +74).
static inline void dv_queue(uint32_t i, uint32_t j, uint32_t samples, uint16_t id, int looping) {
  volatile uint8_t* c = DV_CONFIG(dv_area(), i);
  volatile uint8_t* b = c + 76 + 20 * j;
  dv_w32s(b, 0x20200000u + i * 0x10000u + j * 0x1000u);
  dv_w32s(b + 4, samples);
  b[15] = looping ? 1 : 0;
  dv_w16(b + 16, id);
  dv_w16(c + 74, (uint16_t)(dv_r16(c + 74) | (1u << j)));
  dv_dirty(c, DV_QUEUE);
}
// The status of input i, the same in both areas (ipc_dsp.cpp): enabled, id flag, sync, position,
// buffer id.
static inline int dv_status_is(uint32_t i, uint8_t enabled, uint8_t id_dirty, uint16_t sync,
                               uint32_t position, uint16_t id) {
  for (uint32_t k = 0; k < 2; ++k) {
    volatile const uint8_t* s = DV_STATUS(k ? DV_AREA1 : DV_AREA0, i);
    if (s[0] != enabled || s[1] != id_dirty || dv_r16(s + 2) != sync ||
        dv_r32s(s + 4) != position || dv_r16(s + 8) != id)
      return 0;
  }
  return 1;
}
#endif  // TESTS_GUEST_DSP_VOICE_TEST_H
