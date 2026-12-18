// Shared setup for the DSP's mixer programs: synthetic tones (dsp_mix_tones.h, made by
// tests/guest/dsp_mix.py) copied into linear memory and played by the input configuration of
// 3dbrew "DSP Memory Region" (https://www.3dbrew.org/wiki/DSP_Memory_Region). tests/guest/run.sh
// runs each program a second time with --audio-out and compares the file with dsp_mix.py's
// model of the same timeline. Header only; every function static inline.
#ifndef TESTS_GUEST_DSP_MIX_TEST_H
#define TESTS_GUEST_DSP_MIX_TEST_H
#include "dsp_voice_test.h"
#include "dsp_mix_tones.h"

#define DM_PCM8 1u        // the page's format: bits 0-1 channels (1 = mono), bits 2-3 codec
#define DM_PCM16 5u
#define DM_ADPCM 9u
#define DM_FRONT_BYPASS 0x10u   // format bit 4: ipc_dsp.cpp's ASSUMPTION mixes it as if clear
#define DM_F32_QUARTER 0x3E800000u   // f32 bit patterns: no floating point in these programs
#define DM_F32_THREEQ 0x3F400000u
#define DM_F32_125 0x3FA00000u
#define DM_F32_4 0x40800000u

static inline void dm_copy(uint32_t virt, const void* src, uint32_t n) {
  volatile uint8_t* d = (volatile uint8_t*)virt;
  const uint8_t* s = (const uint8_t*)src;
  for (uint32_t k = 0; k < n; ++k) d[k] = s[k];
}
// The twelve gains f32[3][2][2] (+4): g[k] as bit patterns.
static inline void dm_gains(volatile uint8_t* c, const uint32_t* g) {
  for (uint32_t k = 0; k < 12; ++k) dv_w32(c + 4 + 4 * k, g[k]);
  dv_dirty(c, DV_GAINS);
}
// A voice start: embedded buffer at physical `phys`, its format, +188 (bit 0 ADPCM data given,
// bit 1 looping), the ADPCM data (predictor/scale, y[n-1], y[n-2]), rate, sync count 1, active;
// the offsets and dirty masks are those of 3dbrew "DSP Memory Region" and ipc_dsp.cpp.
static inline void dm_start(uint32_t i, uint32_t phys, uint32_t samples, uint16_t format,
                            uint16_t flags, uint8_t ps, int16_t y1, int16_t y2, uint32_t rate) {
  volatile uint8_t* c = DV_CONFIG(dv_area(), i);
  dv_w32s(c + 172, phys);
  dv_w32s(c + 176, samples);
  dv_w16(c + 180, format);
  c[182] = ps;
  c[183] = 0;
  dv_w16(c + 184, (uint16_t)y1);
  dv_w16(c + 186, (uint16_t)y2);
  dv_w16(c + 188, flags);
  dv_w16(c + 190, 1);
  dv_w32s(c + 164, 0);
  dv_w32(c + 52, rate);
  dv_w16(c + 162, 1);
  c[160] = 1;
  dv_dirty(c, DV_EMBEDDED | DV_RATE | DV_SYNC | DV_ACTIVE);
}
#endif  // TESTS_GUEST_DSP_MIX_TEST_H
