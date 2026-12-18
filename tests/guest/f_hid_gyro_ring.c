// frames: 11620
#include "hid_test.h"
#include "transfer_test.h"

// The gyroscope ring as the game reads it. With EnableGyroscopeLow before frame 1 and the turns
// of f_hid_gyro_ring.input, a reader woken by the gyroscope event at every VBlank pair takes the
// pair's new entries and checks:
//  - they are, for each ring word with a value, an entry holding that word alone, then a 0 entry,
//    in word order, or two 0 entries: 2 to 6; the index (+0x10) is the last; when one landed on
//    index 0, +8 holds the +0 tick before it and +0 a larger one;
//  - every value is 0 or 5..2000 in size (the band, dead zone and cap modelled in
//    runtime/hle/ipc_hid.cpp, ASSUMPTION there);
//  - per word, the game's turn for its values (modelled by the atan series in
//    runtime/hle/ipc_hid.cpp: a = 2 pi 0.01 s (1 + 1e-4 (3.6 s)^2), s = v / 360; computed here
//    by its own series) summed, against the script's turns so far (2^-16 degree; word 0 =
//    -pitch, word 1 = yaw, word 2 = +roll, the axis mapping ASSUMPTION in ipc_hid.cpp): the carry
//    is below 0.05 degree outside the two fast phases and their drain.
// Phases: odd turns on all three axes for 10000 frames; exactly 90 degrees of yaw in 60 frames,
// whose turns must sum to 90 within 0.01 degree; 1 degree a second of pitch for 600 frames, in
// pulses of at least 5 steps; 45.8 degrees a frame on two axes for 10 frames (2000 a word a
// pair, drained after); rest; exactly 440 degrees of yaw at 22 degrees a frame (past one entry's
// cap), which arrives whole: the modelled turns over it are 440 degrees and the carry's change, to
// 1e-6 degree (the carry, before and after, below 0.05); rest; 20.5 degrees of yaw in one frame,
// then rest; turns of 19 to 22 degrees in one frame, 656 x 2^-16 (0.01 degree) apart, each followed
// by a frame at rest: just past one entry's cap, whose rest must arrive at the next frame (the carry
// below 0.05 at every frame but those turns'). The model is computed in double; the game's
// arithmetic is float under its own ASSUMPTION in ipc_hid.cpp.
#define PHASE1_END 10000u
#define PHASE2_END 10060u
#define PHASE3_END 10660u
#define PHASE4_END 10670u
#define PHASE5_END 10760u
#define PHASE6_END 10780u
#define PHASE7_END 10980u
#define SINGLE 10981u
#define SWEEP_FIRST 10991u
#define SWEEP_STEPS 300u
#define LAST_FRAME 11600u

static uint32_t gyro_event, gyro_done;
static uint64_t gyro_stack[1024];
static volatile uint32_t frames_seen;
static double applied[3], total[3];
static double yaw_at_phase1_end, yaw_at_phase5_end, carry_at_phase5_end;
static uint32_t saw_cap, saw_slow;

static void turn_of(uint32_t f, double t[3]) {     // the script's turn at pair f, by ring word
  double yaw = 0, pitch = 0, roll = 0;
  if (f <= PHASE1_END) yaw = 12345, pitch = -6789, roll = 101;
  else if (f <= PHASE2_END) yaw = 98304;
  else if (f <= PHASE3_END) pitch = 1092;
  else if (f <= PHASE4_END) yaw = 3000000, pitch = -3000000;
  else if (f > PHASE5_END && f <= PHASE6_END) yaw = 1441792;
  else if (f == SINGLE) yaw = 1343488;                 // 20.5 degrees
  else if (f >= SWEEP_FIRST && f < SWEEP_FIRST + 2 * SWEEP_STEPS && (f - SWEEP_FIRST) % 2 == 0)
    yaw = 1245184 + 656 * ((f - SWEEP_FIRST) / 2);     // 19 degrees on, in 0.01 steps
  t[0] = -pitch / 65536, t[1] = yaw / 65536, t[2] = roll / 65536;
}

static double fabs_(double x) { return x < 0 ? -x : x; }

static double game_turn(int32_t v) {               // degrees; atan by its series, term by term
  const double pi = 3.14159265358979323846;
  const double s = v / 360.0, k = 3.6 * s;
  const double a = 2 * pi * 0.01 * s * (1 + 1e-4 * k * k);
  double sum = 0, power = a;
  for (int n = 0; n < 40; ++n) {
    sum += (n % 2 ? -power : power) / (2 * n + 1);
    power *= a * a;
  }
  return sum * 180 / pi;
}

static void reader(uint32_t arg) {
  (void)arg;
  const volatile uint8_t* g = (const volatile uint8_t*)0x10002000u + 0x158;
  uint32_t tick_lo = 0, tick_hi = 0, entries = 0;
  for (uint32_t f = 1;; ++f) {
    vb_wait(gyro_event);
    const uint32_t index = *(const volatile uint32_t*)(g + 0x10);
    const uint32_t count = (index - entries % 32 + 1 + 32) % 32;
    CHECK(count >= 2 && count <= 6 && count % 2 == 0);
    const uint32_t lo = *(const volatile uint32_t*)g, hi = *(const volatile uint32_t*)(g + 4);
    int lap = 0, last_word = -1, values = 0;
    for (uint32_t i = 0; i < count; i += 2) {
      const uint32_t at = (entries + i) % 32;
      if (at == 0 || at + 1 == 32) lap = 1;
      const volatile int16_t* e0 = (const volatile int16_t*)(g + 0x20 + 6 * at);
      const volatile int16_t* e1 = (const volatile int16_t*)(g + 0x20 + 6 * ((at + 1) % 32));
      CHECK(e1[0] == 0 && e1[1] == 0 && e1[2] == 0);
      int word = -1;
      for (int k = 0; k < 3; ++k) {
        const int32_t v = e0[k];
        if (v == 0) continue;
        CHECK(word < 0);                              // one word an entry
        word = k;
        CHECK((v >= 5 && v <= 2000) || (v <= -5 && v >= -2000));
        if (v == 2000 || v == -2000) saw_cap = saw_cap + 1;
        if (k == 0 && f > PHASE2_END && f <= PHASE3_END) saw_slow = saw_slow + 1;
        applied[k] += game_turn(v);
      }
      if (word >= 0) {
        CHECK(word > last_word);                      // word order
        last_word = word, ++values;
      } else {
        CHECK(count == 2);                            // two 0 entries only when no word has a value
      }
    }
    CHECK(count == (values == 0 ? 2u : 2u * values));
    if (lap) {
      CHECK(*(const volatile uint32_t*)(g + 8) == tick_lo && *(const volatile uint32_t*)(g + 12) == tick_hi);
      CHECK(hi > tick_hi || (hi == tick_hi && lo > tick_lo));
      tick_lo = lo, tick_hi = hi;
    } else {
      CHECK(lo == tick_lo && hi == tick_hi);
    }
    entries += count;
    double t[3];
    turn_of(f, t);
    for (int k = 0; k < 3; ++k) {
      total[k] += t[k];
      const int fast = (f > PHASE3_END && f <= PHASE4_END + 40) || (f > PHASE5_END && f <= PHASE6_END + 40) ||
                       f == SINGLE || (f >= SWEEP_FIRST && f < SWEEP_FIRST + 2 * SWEEP_STEPS && (f - SWEEP_FIRST) % 2 == 0);
      if (!fast) CHECK(fabs_(total[k] - applied[k]) < 0.05);
    }
    if (f == PHASE1_END) yaw_at_phase1_end = applied[1];
    if (f == PHASE2_END) CHECK(fabs_(applied[1] - yaw_at_phase1_end - 90) < 0.01);
    if (f == PHASE5_END) yaw_at_phase5_end = applied[1], carry_at_phase5_end = total[1] - applied[1];
    if (f == PHASE7_END) {   // the 440 degrees, less what is still carried, plus what was before
      const double carry = total[1] - applied[1];
      CHECK(fabs_(applied[1] - yaw_at_phase5_end - (440 + carry_at_phase5_end - carry)) < 1e-6);
      CHECK(fabs_(carry) < 0.05 && fabs_(carry_at_phase5_end) < 0.05);
    }
    frames_seen = f;
    struct Regs s = {{gyro_done, 0, 0, 0, 0, 0}};
    svc_call(0x18, &s);
  }
}

void test_main(void) {
  vb_setup(&vb_relay, 0, 1);
  vb_done = gsp_new_event();
  CHECK(vb_start_reader() == 0);
  const uint32_t hid = hid_session();
  CHECK(hid_ipc_handles(hid) == 0);
  gyro_event = t_cmd()[7];
  CHECK(hid_map(t_cmd()[3], 1) == 0);
  gyro_done = gsp_new_event();
  t_cmd()[0] = 0x00130000u;                           // EnableGyroscopeLow, before frame 1
  CHECK(hid_send(hid) == 0);
  struct Regs t = {{0x18, (uint32_t)reader, 0, (uint32_t)(gyro_stack + 1024), 0xFFFFFFFEu, 0}};
  svc_call(0x08, &t);
  CHECK(t.r[0] == 0);
  for (;;) {
    CHECK(vb_wait(gyro_done) == 0);
    if (frames_seen == LAST_FRAME) break;
  }
  CHECK(saw_cap >= 20);                               // two words at 2000 for 10 pairs at least
  CHECK(saw_slow >= 100 && saw_slow <= 250);          // 1.67 steps a frame, pulses of 5
  // At rest at the end: the whole of every turn has arrived, but under 0.05 degree per word.
  for (int k = 0; k < 3; ++k) CHECK(fabs_(total[k] - applied[k]) < 0.05);
  PASS("hid_gyro_ring");
  for (;;) vb_wait(vb_done);
}
