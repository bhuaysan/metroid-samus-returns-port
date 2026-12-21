// Aiming by motion's pure half (app/jni/motion_core.cpp) on synthetic event streams with
// jittered timestamps (5-12 ms apart, about 148 Hz): a turn of exactly 90 degrees about each axis
// gives 90 degrees within one unit (2^-16 degree) in the player's axis the mapping names; a device
// at rest with a constant bias and noise drifts less than 0.5 degree over 60 s after the bias's
// first estimate; a gap over 50 ms is not integrated, one of 50 ms is; a turn far below a unit per
// event is not lost (the carried fraction); the words wrap modulo 2^32 and their differences sum
// to the turn; the sensitivity, the inversion and enable. Prints "PASS motion" or each failure.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../../runtime/shared/boundary.h"
#include "motion_core.h"

namespace {
int failures = 0;
void expect(bool ok, int line, const char* what) {
  if (ok) return;
  printf("FAIL line %d: %s\n", line, what);
  ++failures;
}
#define EXPECT(c) expect((c), __LINE__, #c)

constexpr double kPi = 3.14159265358979323846;
constexpr double kUnit = 1.0 / double(boundary::kGyroUnitsPerDegree);  // degrees

// A deterministic generator (an LCG; the test must be the same each run).
struct Rng {
  uint64_t s;
  explicit Rng(uint64_t seed) : s(seed) {}
  uint32_t next() {
    s = s * 6364136223846793005ull + 1442695040888963407ull;
    return uint32_t(s >> 33);
  }
  double uniform() { return (next() + 0.5) / 2147483648.0; }  // (0, 1)
  double gauss() { return sqrt(-2 * log(uniform())) * cos(2 * kPi * uniform()); }
  int64_t jitter_ns() { return 5'000'000 + int64_t(next() % 7'000'001); }  // 5-12 ms
};

// A turn about sensor axis `axis` totalling exactly `deg` degrees over about `sec` seconds, on
// jittered timestamps; the rate is the same at every event, so the integral is rate * span.
void turn(motion::Core& c, int axis, double deg, double sec, uint64_t seed, int64_t t0 = 1000) {
  Rng r(seed);
  int64_t ts[4096];
  int n = 0;
  for (int64_t t = t0; t - t0 < int64_t(sec * 1e9) && n < 4096; t += r.jitter_ns()) ts[n++] = t;
  const double span = double(ts[n - 1] - ts[0]) * 1e-9;
  float w[3] = {0, 0, 0};
  w[axis] = float(deg * kPi / 180.0 / span);
  for (int i = 0; i < n; ++i) c.gyro(ts[i], w);
}

bool near(double v, double want, double tol) { return fabs(v - want) <= tol; }
}  // namespace

int main() {
  // Exactly 90 degrees about each sensor axis, jittered: yaw = +Z, pitch = +X, roll = +Y
  // (motion_core.h, kImuToPlayer), within one unit; the other two axes not moved at all.
  // The tolerance: the rate is a float, as the sensor's (2^-24 of 90 degrees is 0.35 units).
  {
    motion::Core c(motion::Config{});
    turn(c, 2, 90.0, 1.5, 1);
    EXPECT(near(c.degrees(0), 90.0, kUnit));
    EXPECT(c.angle(1) == 0 && c.angle(2) == 0);
    EXPECT(near(double(int32_t(c.angle(0))) * kUnit, 90.0, kUnit));
  }
  {
    motion::Core c(motion::Config{});
    turn(c, 0, 90.0, 1.5, 2);
    EXPECT(near(c.degrees(1), 90.0, kUnit));
    EXPECT(c.angle(0) == 0 && c.angle(2) == 0);
  }
  {
    motion::Core c(motion::Config{});
    turn(c, 1, 90.0, 1.5, 3);
    EXPECT(near(c.degrees(2), 90.0, kUnit));
    EXPECT(near(double(int32_t(c.angle(2))) * kUnit, 90.0, kUnit));
    EXPECT(c.angle(0) == 0 && c.angle(1) == 0);
  }

  // At rest with a constant bias (-0.01 rad/s on one axis, smaller ones on the others) and noise
  // (0.002 rad/s, the accelerometer's 0.02 m/s^2): the bias is estimated, and from that moment on
  // the angles drift less than 0.5 degree over 60 s. Uncorrected it would be 34 degrees.
  {
    motion::Core c(motion::Config{});
    Rng r(7);
    const double b[3] = {-0.01, 0.004, 0.002};
    const double g[3] = {-0.47, -0.65, 9.61};
    int64_t t = 5000;
    int64_t t_est = -1;
    double at_est[3] = {0, 0, 0};
    int64_t ta = t;
    while (t_est < 0 || t - t_est < 60'000'000'000) {
      float w[3];
      for (int i = 0; i < 3; ++i) w[i] = float(b[i] + 0.002 * r.gauss());
      c.gyro(t, w);
      if (t_est < 0 && c.biased()) {
        t_est = t;
        for (int i = 0; i < 3; ++i) at_est[i] = c.degrees(i);
      }
      while (ta <= t) {  // the accelerometer at 100 Hz
        float a[3];
        for (int i = 0; i < 3; ++i) a[i] = float(g[i] + 0.02 * r.gauss());
        c.accel(ta, a);
        ta += 10'000'000;
      }
      t += r.jitter_ns();
      if (t > 200'000'000'000) break;
    }
    EXPECT(t_est > 0 && t_est < 2'000'000'000);  // the first estimate within about 0.5 s
    for (int i = 0; i < 3; ++i) {
      const double drift = c.degrees(i) - at_est[i];
      if (fabs(drift) >= 0.5) printf("  axis %d drifts %.3f degrees in 60 s\n", i, drift);
      EXPECT(fabs(drift) < 0.5);
      EXPECT(fabs(c.bias()[i] - b[i]) < 0.0005);
    }
    EXPECT(c.still());
    EXPECT(near(c.gravity()[2], 9.61, 0.1));
  }

  // A turning device is not taken for a bias: a steady 1 rad/s yaw for 3 s leaves no estimate,
  // and the turn is integrated in full.
  {
    motion::Core c(motion::Config{});
    turn(c, 2, 3 * 180.0 / kPi, 3.0, 11);
    EXPECT(!c.biased());
    EXPECT(near(c.degrees(0), 3 * 180.0 / kPi, kUnit * 2));
  }

  // The trapezoid: a rate rising linearly in time (0 to 2 rad/s over 1 s about Y, sampled at each
  // jittered event time) turns exactly 1 rad (the trapezoid is exact for a straight line; within 2
  // units, the rates being floats); the rectangle rule on either end would be off by half the sum
  // of the squared steps, about 0.5 degree.
  {
    motion::Core c(motion::Config{});
    Rng r(21);
    int64_t ts[400];
    int n = 0;
    for (int64_t t = 0; t <= 1'000'000'000 && n < 400; t += r.jitter_ns()) ts[n++] = t;
    double want_rad = 0;
    for (int i = 0; i < n; ++i) {
      const float w[3] = {0, 0, float(2.0 * double(ts[i]) * 1e-9)};
      c.gyro(ts[i], w);
      // (the float rate, as the core sees it)
      if (i > 0) {
        const double a = double(float(2.0 * double(ts[i - 1]) * 1e-9)), b = double(w[2]);
        want_rad += (a + b) * 0.5 * double(ts[i] - ts[i - 1]) * 1e-9;
      }
    }
    const double want = want_rad * 180.0 / kPi;
    if (!near(c.degrees(0), want, 2 * kUnit)) printf("  ramp: %.6f degrees, want %.6f\n", c.degrees(0), want);
    EXPECT(near(c.degrees(0), want, 2 * kUnit));
    EXPECT(near(want_rad, double(ts[n - 1] * 1e-9) * double(ts[n - 1] * 1e-9), 1e-6));
  }

  // A slow steady yaw after the bias is known is a turn, not bias. The device at rest (bias
  // -0.01 rad/s about Z, noise 0.002, gravity still) for 15 s, then turning at
  // 0.03 rad/s (1.7 degrees/s; every half second a still window, its mean 0.03 off the bias, over
  // kTrackMax) for 20 s: 34.38 degrees of yaw within 0.2 degree, and the bias where it was.
  {
    motion::Core c(motion::Config{});
    Rng r(13);
    int64_t t = 1000;
    auto step = [&](double wy) {
      const float w[3] = {float(0.002 * r.gauss()), float(0.002 * r.gauss()),
                          float(-0.01 + wy + 0.002 * r.gauss())};
      c.gyro(t, w);
      const float a[3] = {float(0.02 * r.gauss()), float(0.02 * r.gauss()), float(9.81 + 0.02 * r.gauss())};
      c.accel(t + 1, a);
      t += r.jitter_ns();
    };
    while (t < 15'000'000'000) step(0.0);
    EXPECT(c.biased() && fabs(c.bias()[2] + 0.01) < 0.0005);
    const double d0 = c.degrees(0);
    const int64_t t1 = t;
    while (t - t1 < 20'000'000'000) step(0.03);
    const double turned = c.degrees(0) - d0, want = 0.03 * double(t - t1) * 1e-9 * 180.0 / kPi;
    if (!near(turned, want, 0.2)) printf("  slow yaw: %.3f degrees, want %.3f\n", turned, want);
    EXPECT(near(turned, want, 0.2));
    EXPECT(fabs(c.bias()[2] + 0.01) < 0.0005);
  }

  // A gap: 1 rad/s about Z, events 10 ms apart, one gap of 100 ms: that interval is not integrated
  // (the event after it only re-anchors); a gap of exactly 50 ms is.
  static const int kGapMs[] = {100, 50};
  for (const int gap_ms : kGapMs) {
    motion::Core c(motion::Config{});
    const float w[3] = {0, 0, 1.0f};
    int64_t t = 0;
    for (int i = 0; i <= 100; ++i, t += 10'000'000) c.gyro(t, w);       // 1.00 s
    t += int64_t(gap_ms) * 1'000'000 - 10'000'000;                         // the gap
    for (int i = 0; i <= 100; ++i, t += 10'000'000) c.gyro(t, w);       // 1.00 s more
    const double want = (2.0 + (gap_ms == 50 ? 0.05 : 0.0)) * 180.0 / kPi;
    if (!near(c.degrees(0), want, kUnit)) printf("  gap %d ms: %.6f, want %.6f\n", gap_ms, c.degrees(0), want);
    EXPECT(near(c.degrees(0), want, kUnit));
    EXPECT(c.gaps() == (gap_ms == 50 ? 1u : 2u));
  }
  // A time that goes back, and reanchor() (a pause): neither interval is integrated.
  {
    motion::Core c(motion::Config{});
    const float w[3] = {0, 0, 1.0f};
    c.gyro(100'000'000, w);
    c.gyro(110'000'000, w);  // 10 ms
    c.gyro(105'000'000, w);  // back: re-anchors
    c.gyro(115'000'000, w);  // 10 ms
    c.reanchor();
    c.gyro(125'000'000, w);  // re-anchors
    c.gyro(135'000'000, w);  // 10 ms
    EXPECT(near(c.degrees(0), 0.03 * 180.0 / kPi, kUnit));
    EXPECT(c.gaps() == 3);
  }

  // A turn of 0.3 units per event (far below the unit) for 10000 events: 3000 units, not 0 - the
  // fraction is carried, never truncated away.
  {
    motion::Core c(motion::Config{});
    const double rad_per_unit = kPi / 180.0 * kUnit;
    const float w[3] = {0, 0, float(0.3 * rad_per_unit / 0.01)};
    // (the accelerometer shakes between the events, so no window is still and so steady a turn is
    // not taken for the bias)
    const float shake[2][3] = {{0, 0, 9.8f}, {0, 0, 10.5f}};
    for (int i = 0; i <= 10000; ++i) {
      c.gyro(int64_t(i) * 10'000'000, w);
      c.accel(int64_t(i) * 10'000'000 + 1, shake[0]);
      c.accel(int64_t(i) * 10'000'000 + 2, shake[1]);
    }
    EXPECT(!c.biased());
    const double units = c.degrees(0) / kUnit;
    if (!near(units, 3000.0, 1.0)) printf("  0.3 units per event: %.3f units\n", units);
    EXPECT(near(units, 3000.0, 1.0));
    EXPECT(near(double(c.angle(0)), 3000.0, 1.0));
  }

  // The wrap: 100 turns (36000 degrees, past 2^31 units = 32768 degrees) in 5 s: the word is the
  // sum modulo 2^32 (negative as an int32 past 32768 degrees), and its differences between events
  // (boundary::gyro_delta, the guest's) sum to the whole turn.
  {
    motion::Core c(motion::Config{});
    const float w[3] = {0, 0, float(36000.0 * kPi / 180.0 / 5.0)};
    uint32_t before = c.angle(0);
    int64_t sum = 0;
    bool negative = false;
    for (int i = 0; i <= 500; ++i) {
      c.gyro(int64_t(i) * 10'000'000, w);
      sum += boundary::gyro_delta(c.angle(0), before);
      before = c.angle(0);
      negative = negative || int32_t(c.angle(0)) < 0;
    }
    const double deg = c.degrees(0);
    EXPECT(near(deg, 36000.0, 0.001));
    EXPECT(negative);
    EXPECT(c.angle(0) == uint32_t(uint64_t(int64_t(floor(deg / kUnit)))));
    EXPECT(near(double(sum) * kUnit, deg, kUnit));
  }

  // The options: half the sensitivity is 45 degrees; bit 0 turns yaw the other way, bit 1 pitch,
  // neither roll; disabled, nothing.
  {
    motion::Config cfg;
    cfg.sens_pct = 50;
    motion::Core c(cfg);
    turn(c, 2, 90.0, 1.5, 4);
    EXPECT(near(c.degrees(0), 45.0, kUnit));
  }
  for (uint32_t inv = 0; inv < 4; ++inv) {
    motion::Config cfg;
    cfg.invert = inv;
    motion::Core c(cfg);
    turn(c, 2, 90.0, 1.5, 5);
    turn(c, 0, 90.0, 1.5, 6, 3'000'000'000);
    turn(c, 1, 90.0, 1.5, 7, 6'000'000'000);
    EXPECT(near(c.degrees(0), (inv & 1) ? -90.0 : 90.0, 2 * kUnit));
    EXPECT(near(c.degrees(1), (inv & 2) ? -90.0 : 90.0, 2 * kUnit));
    EXPECT(near(c.degrees(2), 90.0, 2 * kUnit));
  }
  {
    motion::Config cfg;
    cfg.enable = false;
    motion::Core c(cfg);
    turn(c, 2, 90.0, 1.5, 8);
    EXPECT(c.angle(0) == 0 && c.angle(1) == 0 && c.angle(2) == 0);
  }

  // A slow steady yaw during the first still window, then the device at rest (true bias 0, noise
  // 0.002 rad/s, the accelerometer still) for 60 s. At 0.05 rad/s (2.9 degrees/s) the window is a
  // turn, never the bias; at 0.02 rad/s it becomes the bias, and the windows at rest, refused by
  // it, replace it within a few seconds. Either way the angle at rest moves less than 0.5 degree
  // from 10 s after the turn to its end, and the bias ends near 0. Never locked for the run.
  static const double kLockTurn[] = {0.05, 0.02};
  for (const double turn_rate : kLockTurn) {
    motion::Core c(motion::Config{});
    Rng r(17);
    int64_t t = 1000, ta = t;
    auto step = [&](double wy) {
      const float w[3] = {float(0.002 * r.gauss()), float(0.002 * r.gauss()),
                          float(wy + 0.002 * r.gauss())};
      c.gyro(t, w);
      while (ta <= t) {
        const float a[3] = {float(0.02 * r.gauss()), float(0.02 * r.gauss()), float(9.8 + 0.02 * r.gauss())};
        c.accel(ta, a);
        ta += 10'000'000;
      }
      t += 7'000'000;
    };
    while (t < 1'000'000'000) step(turn_rate);
    const int64_t t1 = t;
    while (t - t1 < 10'000'000'000) step(0.0);
    const double at10 = c.degrees(0);
    while (t - t1 < 60'000'000'000) step(0.0);
    const double drift = c.degrees(0) - at10;
    if (fabs(drift) >= 0.5 || fabs(c.bias()[2]) >= 0.001)
      printf("  turn %.2f rad/s in the first window: drift %.3f degrees over 50 s at rest, bias %.5f, re-estimated %llu\n",
             turn_rate, drift, c.bias()[2], (unsigned long long)c.reacquired());
    EXPECT(fabs(drift) < 0.5);
    EXPECT(fabs(c.bias()[2]) < 0.001);
    EXPECT(c.biased() && c.still());
    EXPECT(c.reacquired() == (turn_rate > 0.03 ? 0u : 1u));  // 0.05: refused by kBiasMax at once
  }

  // A well-supported bias is still replaced within kReacquireMax. The device at rest 150 s (offset
  // -0.01 rad/s about Z: about 300 windows of support), then the sensor's offset steps to +0.005 (a
  // temperature step) and it rests 90 s more: the new offset is the bias after at most 60 s of
  // windows (one re-estimate), and over the last 20 s the angle moves less than 0.5 degree.
  // Support-scaled alone, the need would be about 600 windows (300 s): the step would drift for the
  // rest of a session.
  {
    motion::Core c(motion::Config{});
    Rng r(23);
    int64_t t = 1000;
    double offset = -0.01;
    auto step = [&]() {
      const float w[3] = {float(0.002 * r.gauss()), float(0.002 * r.gauss()),
                          float(offset + 0.002 * r.gauss())};
      c.gyro(t, w);
      const float a[3] = {float(0.02 * r.gauss()), float(0.02 * r.gauss()), float(9.81 + 0.02 * r.gauss())};
      c.accel(t + 1, a);
      t += r.jitter_ns();
    };
    while (t < 150'000'000'000) step();
    EXPECT(fabs(c.bias()[2] + 0.01) < 0.0005 && c.reacquired() == 0);
    offset = 0.005;
    const int64_t t1 = t;
    while (t - t1 < 70'000'000'000) step();
    const double at70 = c.degrees(0);
    while (t - t1 < 90'000'000'000) step();
    const double drift = c.degrees(0) - at70;
    if (fabs(drift) >= 0.5 || fabs(c.bias()[2] - 0.005) >= 0.001)
      printf("  offset step after 150 s at rest: drift %.3f degrees in the last 20 s, bias %.5f, re-estimated %llu\n",
             drift, c.bias()[2], (unsigned long long)c.reacquired());
    EXPECT(c.reacquired() == 1);
    EXPECT(fabs(c.bias()[2] - 0.005) < 0.001);
    EXPECT(fabs(drift) < 0.5);
  }

  // A slow turn broken by short holds is never summed into a new bias. At rest 5 s (offset -0.01
  // rad/s about Z; about 10 windows of support), then 20 times
  // 3 s of a slow yaw at 0.035 rad/s (0.025 as the sensor reads it: under kBiasMax, a possible
  // bias; the step over kStillGyroSpread, so no window holds turn and rest) and a 0.7 s hold: each
  // hold's window agrees with the bias and ends the candidate the turn's windows began (about 6,
  // under the 21 needed), so no re-estimate though the turn's windows (about 120) outnumber twice
  // the holds' and the rest's; the turns are integrated (120.3 degrees within 1) and the bias stays.
  {
    motion::Core c(motion::Config{});
    Rng r(29);
    int64_t t = 1000;
    auto run = [&](double sec, double wy) {
      const int64_t t0 = t;
      while (t - t0 < int64_t(sec * 1e9)) {
        const float w[3] = {float(0.002 * r.gauss()), float(0.002 * r.gauss()),
                            float(-0.01 + wy + 0.002 * r.gauss())};
        c.gyro(t, w);
        const float a[3] = {float(0.02 * r.gauss()), float(0.02 * r.gauss()), float(9.81 + 0.02 * r.gauss())};
        c.accel(t + 1, a);
        t += r.jitter_ns();
      }
    };
    run(5.0, 0.0);
    const double d0 = c.degrees(0);
    for (int i = 0; i < 20; ++i) run(3.0, 0.035), run(0.7, 0.0);
    const double turned = c.degrees(0) - d0, want = 20 * 3.0 * 0.035 * 180.0 / kPi;
    if (!near(turned, want, 1.0) || c.reacquired() != 0)
      printf("  slow turns between rests: %.3f degrees, want %.3f, bias %.5f, re-estimated %llu\n", turned,
             want, c.bias()[2], (unsigned long long)c.reacquired());
    EXPECT(c.reacquired() == 0);
    EXPECT(near(turned, want, 1.0));
    EXPECT(fabs(c.bias()[2] + 0.01) < 0.0005);
  }

  // Refused windows that disagree are not one candidate. After 5 s at rest (offset -0.01 rad/s),
  // 20 times a slow pan of 3 s at +0.03 rad/s and 3 s at -0.015
  // (0.02 and -0.025 as the sensor reads them: both under kBiasMax, both refused by the bias,
  // 0.045 apart): each pan's windows (about 6, under the 21 needed) start a new candidate, so no
  // re-estimate; the pans are integrated (51.6 degrees within 1). Averaged together they would
  // make a bias of about -0.0025.
  {
    motion::Core c(motion::Config{});
    Rng r(31);
    int64_t t = 1000;
    auto run = [&](double sec, double wy) {
      const int64_t t0 = t;
      while (t - t0 < int64_t(sec * 1e9)) {
        const float w[3] = {float(0.002 * r.gauss()), float(0.002 * r.gauss()),
                            float(-0.01 + wy + 0.002 * r.gauss())};
        c.gyro(t, w);
        const float a[3] = {float(0.02 * r.gauss()), float(0.02 * r.gauss()), float(9.81 + 0.02 * r.gauss())};
        c.accel(t + 1, a);
        t += r.jitter_ns();
      }
    };
    run(5.0, 0.0);
    const double d0 = c.degrees(0);
    for (int i = 0; i < 20; ++i) run(3.0, 0.03), run(3.0, -0.015);
    const double turned = c.degrees(0) - d0, want = 20 * 3.0 * 0.015 * 180.0 / kPi;
    if (!near(turned, want, 1.0) || c.reacquired() != 0)
      printf("  disagreeing pans: %.3f degrees, want %.3f, bias %.5f, re-estimated %llu\n", turned, want,
             c.bias()[2], (unsigned long long)c.reacquired());
    EXPECT(c.reacquired() == 0);
    EXPECT(near(turned, want, 1.0));
    EXPECT(fabs(c.bias()[2] + 0.01) < 0.0005);
  }

  // A NaN or an infinity in a gyro or accelerometer event is dropped. 1 rad/s about Z, events
  // 10 ms apart for 1 s, every 10th gyro event NaN, Inf or -Inf on one axis, the accelerometer NaN
  // between: the yaw is still 1 rad within one unit (a dropped event's 20 ms are integrated from
  // the event before), pitch and roll 0, the bias still finite, and later events still move the
  // angle.
  {
    motion::Core c(motion::Config{});
    const float bad[3] = {NAN, INFINITY, -INFINITY};
    for (int i = 0; i <= 100; ++i) {
      float w[3] = {0, 0, 1.0f};
      if (i % 10 == 5) w[i / 10 % 3] = bad[i / 10 % 3];
      c.gyro(int64_t(i) * 10'000'000, w);
      const float a[3] = {NAN, 0, 9.8f};
      c.accel(int64_t(i) * 10'000'000 + 1, a);
    }
    if (!near(c.degrees(0), 180.0 / kPi, kUnit)) printf("  NaN/Inf events: yaw %.6f degrees\n", c.degrees(0));
    EXPECT(near(c.degrees(0), 180.0 / kPi, kUnit));
    EXPECT(c.angle(1) == 0 && c.angle(2) == 0);
    EXPECT(c.dropped() == 10 + 101);
    EXPECT(isfinite(c.bias()[0]) && isfinite(c.bias()[2]) && isfinite(c.bias()[2]));
    EXPECT(isfinite(c.gravity()[0]));
  }

  // The log line's text.
  {
    motion::Core c(motion::Config{});
    turn(c, 2, 90.0, 1.5, 9);
    char line[512];
    c.describe(line, sizeof line, 148.0);
    EXPECT(strstr(line, "gyro 148.0 events/s, bias +0.00000 +0.00000 +0.00000 rad/s (not yet estimated)") == line);
    EXPECT(strstr(line, "angles yaw +90.000 pitch +0.000 roll +0.000 deg, gaps 1") != nullptr);
  }

  // Gravity: none before the first accelerometer event; a still device held 44 degrees from flat
  // (0, 6.77, 7.06) m/s^2 on jittered timestamps is v / 9.81 * 512 rounded to the nearest on each
  // axis, in the sensor's own axes and sense (the lower panel's frame); lying flat (0, 0, 9.81) is
  // exactly (0, 0, 512).
  {
    motion::Core c(motion::Config{});
    int32_t g[3] = {1, 1, 1};
    c.gravity_words(g);
    EXPECT(g[0] == 0 && g[1] == 0 && g[2] == 0);
    Rng r(21);
    int64_t t = 1000;
    for (int i = 0; i < 300; ++i, t += r.jitter_ns()) {
      const float a[3] = {0.0f, 6.77f, 7.06f};
      c.accel(t, a);
    }
    c.gravity_words(g);
    EXPECT(g[0] == 0 && g[1] == int32_t(floor(double(6.77f) / 9.81 * 512 + 0.5)) &&
           g[2] == int32_t(floor(double(7.06f) / 9.81 * 512 + 0.5)));
    EXPECT(g[1] == 353 && g[2] == 368);
    for (int i = 0; i < 300; ++i, t += r.jitter_ns()) {
      const float a[3] = {0.0f, 0.0f, 9.81f};
      c.accel(t, a);
    }
    c.gravity_words(g);
    EXPECT(g[0] == 0 && g[1] == 0 && g[2] == 512);
  }
  // The low-pass: alpha = tau / (tau + dT) on the events' own times (tau 50 ms). From flat, a
  // step to (0, 9.81, 0) every 5 ms: after 10 events (50 ms) y is 9.81 (1 - (50/55)^10) and z
  // 9.81 (50/55)^10, each a word within one unit; one event of 5 g between still ones moves the
  // output by 5 g x 5/55 only; a reanchor (a pause) takes the next event as it is; a time going
  // back leaves the output as it was.
  {
    motion::Core c(motion::Config{});
    const float flat[3] = {0.0f, 0.0f, 9.81f}, up[3] = {0.0f, 9.81f, 0.0f};
    int64_t t = 1'000'000;
    c.accel(t, flat);
    int32_t g[3];
    c.gravity_words(g);
    EXPECT(g[0] == 0 && g[1] == 0 && g[2] == 512);   // the first event as it is
    for (int i = 0; i < 10; ++i) c.accel(t += 5'000'000, up);
    const double keep = pow(50.0 / 55.0, 10);
    c.gravity_words(g);
    if (!(fabs(g[1] - 512 * (1 - keep)) <= 1 && fabs(g[2] - 512 * keep) <= 1))
      printf("  low-pass step: y %d z %d, want %.2f %.2f\n", g[1], g[2], 512 * (1 - keep), 512 * keep);
    EXPECT(fabs(g[1] - 512 * (1 - keep)) <= 1 && fabs(g[2] - 512 * keep) <= 1);
    for (int i = 0; i < 200; ++i) c.accel(t += 5'000'000, up);
    c.gravity_words(g);
    EXPECT(g[0] == 0 && g[1] == 512 && g[2] == 0);
    const float shake[3] = {5 * 9.81f, 9.81f, 0.0f};
    c.accel(t += 5'000'000, shake);
    c.gravity_words(g);
    EXPECT(g[0] == int32_t(floor(5.0 * 512 * 5 / 55 + 0.5)) && g[1] == 512);
    const float back[3] = {0.0f, -9.81f, 0.0f};
    c.accel(t - 1'000'000, back);                    // earlier than the last: no change
    int32_t same[3];
    c.gravity_words(same);
    EXPECT(same[0] == g[0] && same[1] == g[1] && same[2] == g[2]);
    c.reanchor();
    c.accel(t += 5'000'000, flat);
    c.gravity_words(g);
    EXPECT(g[0] == 0 && g[1] == 0 && g[2] == 512);   // after a pause: its first event as it is
  }
  // The range: +-100 g is held at +-kGravityMax; enable off gives no gravity at all; the log
  // line names what is sent.
  {
    motion::Core c(motion::Config{});
    const float big[3] = {981.0f, -981.0f, 0.0f};
    c.accel(1000, big);
    int32_t g[3];
    c.gravity_words(g);
    EXPECT(g[0] == boundary::kGravityMax && g[1] == -boundary::kGravityMax && g[2] == 0);
    motion::Config off;
    off.enable = false;
    motion::Core d(off);
    const float flat[3] = {0.0f, 0.0f, 9.81f};
    d.accel(1000, flat);
    d.gravity_words(g);
    EXPECT(g[0] == 0 && g[1] == 0 && g[2] == 0);
    motion::Core e(motion::Config{});
    e.accel(1000, flat);
    char line[512];
    e.describe(line, sizeof line, 148.0);
    EXPECT(strstr(line, ", gravity sent 0 0 512") != nullptr);
  }

  if (failures == 0) printf("PASS motion\n");
  return failures == 0 ? 0 : 1;
}
