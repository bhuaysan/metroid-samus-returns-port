#include "dsp_mix_test.h"

// The aux buses (runtime/hle/ipc_dsp.cpp, dsp_aux_frame). Input 0 plays the looping PCM16 sine
// at rate 1.0 with mix 0 gains left 0.5, right 0.25, mix 1 (bus 0) gains 1.0, 0.5, 0, 0.25 and
// mix 2 (bus 1) 0.25, 0, 0, 0. Structure 5 (layout assumed by ipc_dsp.cpp) enables both buses
// (+40, +42 = 1, dirty bits 8, 9), sets their volumes 0.5 and 1.0 (+8, +12, bits 24, 25) and
// sends an effect block with only its field at +2, 0 (mask 1 at +84, bit 12). The program then
// plays the game's part on structure 8 (5120 bytes at area + 0x29E0): after frame 1 it finds
// the bus of frame 1, planar (bus k's channel c at word 640 k + 160 c + sample), in the area
// the next frame reads, and puts its "effect output" there; frame 2's output carries it by the
// buses' volumes (left = channels 0 + 2, right = 1 + 3). Frame 3 returns the bus of frame 2 as
// the DSP left it. Before frame 4 bus 0 is disabled: frame 4 neither returns nor writes it.
// tests/guest/run.sh compares the --audio-out file with tests/guest/dsp_mix.py's model
// (model_aux) of these 4 frames.
#define AUX(area) ((volatile uint8_t*)((area) + 0x29E0u))
#define AUX_W(area, bus, ch, k) (AUX(area) + 4u * (640u * (bus) + 160u * (ch) + (k)))

static int32_t aux_r(uint32_t area, uint32_t bus, uint32_t ch, uint32_t k) {
  return (int32_t)dv_r32(AUX_W(area, bus, ch, k));
}
// Sample g (from the voice's start) of the sine as the mixer takes it at rate 1.0: the sample
// before the position (f = 0), 0 before the first.
static int32_t sine_at(uint32_t g) { return g == 0 ? 0 : kSine16[(g - 1) % 64]; }

void test_main(void) {
  dv_setup();
  dm_copy(0x30000000u, kSine16, sizeof kSine16);
  dm_start(0, 0x20000000u, 64, DM_PCM16, 2, 0, 0, 0, DV_F32_1);
  static const uint32_t g0[12] = {DV_F32_HALF, DM_F32_QUARTER, 0, 0, DV_F32_1, DV_F32_HALF, 0,
                                  DM_F32_QUARTER, DM_F32_QUARTER, 0, 0, 0};
  dm_gains(DV_CONFIG(dv_area(), 0), g0);
  volatile uint8_t* c5 = DV_CONFIG5(dv_area());
  dv_w16(c5 + 40, 1);
  dv_w16(c5 + 42, 1);
  dv_w32(c5 + 8, DV_F32_HALF);
  dv_w32(c5 + 12, DV_F32_1);
  dv_w16(c5 + 84, 1);
  dv_w16(c5 + 86, 0);
  dv_dirty(c5, (3u << 8) | (3u << 24) | (1u << 12));
  dv_frame();   // frame 1
  // The bus of frame 1 is in the area frame 2 reads: channel by channel, by the mix-1 and mix-2
  // gains (0.5 and 0.25 of a sample truncate toward zero, as C's division by 2 and 4).
  uint32_t a = dv_area();
  for (uint32_t k = 0; k < 160; ++k) {
    const int32_t s = sine_at(k);
    CHECK(aux_r(a, 0, 0, k) == s && aux_r(a, 0, 1, k) == s / 2 && aux_r(a, 0, 2, k) == 0 &&
          aux_r(a, 0, 3, k) == s / 4);
    CHECK(aux_r(a, 1, 0, k) == s / 4 && aux_r(a, 1, 1, k) == 0 && aux_r(a, 1, 3, k) == 0);
  }
  // The game's part: its effect output in place of the bus.
  for (uint32_t k = 0; k < 160; ++k) {
    dv_w32(AUX_W(a, 0, 0, k), 1000);
    dv_w32(AUX_W(a, 0, 1, k), (uint32_t)-4000);
    dv_w32(AUX_W(a, 0, 2, k), 2000);
    dv_w32(AUX_W(a, 0, 3, k), 0);
    dv_w32(AUX_W(a, 1, 0, k), 0);
    dv_w32(AUX_W(a, 1, 1, k), 600);
    dv_w32(AUX_W(a, 1, 2, k), 0);
    dv_w32(AUX_W(a, 1, 3, k), (uint32_t)-k);
  }
  dv_frame();   // frame 2: returns those; its bus goes to the other area
  a = dv_area();
  CHECK(aux_r(a, 0, 0, 7) == sine_at(160 + 7) && aux_r(a, 1, 0, 7) == sine_at(160 + 7) / 4);
  dv_frame();   // frame 3: returns frame 2's bus as the DSP wrote it
  volatile uint8_t* c5b = DV_CONFIG5(dv_area());
  dv_w16(c5b + 40, 0);
  dv_dirty(c5b, 1u << 8);
  const uint32_t other = dv_area() == DV_AREA0 ? DV_AREA1 : DV_AREA0;
  dv_frame();   // frame 4: bus 0 off
  // Frame 4 wrote bus 1 into the area frame 5 would read, and left bus 0 there as frame 2 wrote it.
  CHECK(aux_r(other, 0, 0, 7) == sine_at(160 + 7));
  CHECK(aux_r(other, 1, 0, 7) == sine_at(480 + 7) / 4);
  PASS("dsp_mix_aux");
}
