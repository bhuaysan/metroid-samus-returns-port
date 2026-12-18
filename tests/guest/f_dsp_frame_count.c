// frames: 1200
#include "dsp_test.h"
#include "vblank_test.h"

// The counterpart of f_dsp_frame for the two orders it does not pin:
//  - a tie: audio frame 4091 and VBlank pair 1200 fall due at the same tick, 5362237120
//    (20 s: 4091 x 160 / 32728 = 1200 / 60, the first tie of the two grids). The pair goes
//    first: when main runs after pair 1200, the sound thread has seen 4090 frames, not 4091;
//  - an overdue frame: by then the clock has passed frame 4091's time, so it is raised at the
//    next idle, at once: the clock neither moves back nor on to another grid point.
// --frames 1200 ends the run where pair 1201 would be raised, after 4094 audio frames
// (tests/guest/run.sh checks "dsp: 4094 audio frames"). The counts are by the formulas of
// f_dsp_frame. The tick rate is 3dbrew "Hardware" (https://www.3dbrew.org/wiki/Hardware), the
// 160 samples per audio frame 3dbrew "DSP Memory Region"
// (https://www.3dbrew.org/wiki/DSP_Memory_Region).
static uint32_t relay, vb_done, snd_event, snd_done;
static volatile uint32_t vb_count, snd_frames;
static volatile uint64_t snd_tick;
static uint64_t vb_stack[256], snd_stack[256];

static void reader(uint32_t arg) {
  (void)arg;
  for (;;) {
    CHECK(vb_wait(relay) == 0);
    while (vb_int()[1] != 0) {
      const uint32_t i = vb_int()[0];
      vb_count = vb_count + 1;
      vb_int()[0] = (uint8_t)(i + 1 == 0x34 ? 0 : i + 1);
      vb_int()[1] = (uint8_t)(vb_int()[1] - 1);
    }
    if (vb_done != 0) {
      struct Regs s = {{vb_done, 0, 0, 0, 0, 0}};
      svc_call(0x18, &s);                             // SignalEvent: wakes main
    }
  }
}
static void snd_thread(uint32_t arg) {
  (void)arg;
  for (;;) {
    CHECK(vb_wait(snd_event) == 0);
    vb_clear(snd_event);                              // ClearEvent: STICKY
    snd_tick = vb_tick();
    snd_frames = snd_frames + 1;
    if (snd_frames == 4091) {
      struct Regs s = {{snd_done, 0, 0, 0, 0, 0}};
      svc_call(0x18, &s);                             // SignalEvent: main looks
    }
  }
}

void test_main(void) {
  vb_setup(&relay, 0, 1);
  vb_done = gsp_new_event();
  snd_done = gsp_new_event();
  struct Regs c = {{0x2F, (uint32_t)reader, 0, (uint32_t)(vb_stack + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &c);
  CHECK(c.r[0] == 0);
  const uint32_t dsp = dsp_ready(&snd_event);
  dsp_write_pipe(dsp, 2, 0);
  dsp_set_semaphore(dsp, 0x4000);
  CHECK(vb_wait(snd_event) == 0);
  vb_clear(snd_event);
  struct Regs t = {{0x18, (uint32_t)snd_thread, 0, (uint32_t)(snd_stack + 256), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &t);
  CHECK(t.r[0] == 0);
  for (uint32_t j = 1; j <= 1200; ++j) CHECK(vb_wait(vb_done) == 0);
  const uint64_t pair = 5362237120ull;                // VBlank pair 1200 = audio frame 4091
  const uint64_t now = vb_tick();
  CHECK(now > pair && now < pair + 8u * 268u);        // main runs right after pair 1200
  CHECK(snd_frames == 4090);                          // the tie went to the pair
  CHECK(vb_wait(snd_done) == 0);                      // the next idle: frame 4091, overdue
  CHECK(snd_tick > now && snd_tick < now + 8u * 268u);   // raised at once
  PASS("dsp_frame_count");
  for (;;) CHECK(vb_wait(vb_done) == 0);              // frames 4092-4094, then END
}
