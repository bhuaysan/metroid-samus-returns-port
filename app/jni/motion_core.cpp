// Aiming by motion, the app's pure half: motion_core.h says what it does and why.
#include "motion_core.h"

#include <math.h>
#include <stdio.h>

#include "../../runtime/shared/boundary.h"

namespace motion {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kUnitsPerRad = 180.0 / kPi * double(boundary::kGyroUnitsPerDegree);
double absd(double v) { return v < 0 ? -v : v; }
bool finite3(const float v[3]) { return isfinite(v[0]) && isfinite(v[1]) && isfinite(v[2]); }
}  // namespace

Core::Core(const Config& cfg) : cfg_(cfg) {
  for (int i = 0; i < 3; ++i) {
    double s = cfg.enable ? kUnitsPerRad * double(cfg.sens_pct) / 100.0 : 0.0;
    if (i < 2 && (cfg.invert >> i & 1u) != 0) s = -s;  // bit 0 yaw, bit 1 pitch
    scale_[i] = s;
  }
  window_reset();
}

void Core::reanchor() {
  anchored_ = false;
  lp_on_ = false;  // the gravity after a pause starts from its first event, not the old mean
  window_reset();
}

void Core::gravity_words(int32_t out[3]) const {
  for (int i = 0; i < 3; ++i) {
    double v = lp_on_ && cfg_.enable ? floor(lp_[i] / kStandardGravity * boundary::kGravityUnitsPerG + 0.5) : 0.0;
    const double m = double(boundary::kGravityMax);
    v = v < -m ? -m : v > m ? m : v;
    out[i] = int32_t(v);
  }
}

void Core::window_reset() {
  win_n_ = 0;
  win_acc_ = false;
}

double Core::degrees(int axis) const {
  return (double(whole_[axis]) + frac_[axis]) / double(boundary::kGyroUnitsPerDegree);
}

void Core::accel(int64_t t, const float a[3]) {
  if (!finite3(a)) {
    ++dropped_;
    return;
  }
  for (int i = 0; i < 3; ++i) grav_[i] = a[i];
  // The low-pass (motion_core.h, "Gravity"): alpha = tau / (tau + dT); a time that does not go
  // forward leaves it as it is.
  if (!lp_on_) {
    for (int i = 0; i < 3; ++i) lp_[i] = a[i];
    lp_on_ = true;
    lp_t_ = t;
  } else if (t > lp_t_) {
    const double alpha = double(kGravityTauNs) / double(kGravityTauNs + (t - lp_t_));
    for (int i = 0; i < 3; ++i) lp_[i] = alpha * lp_[i] + (1.0 - alpha) * a[i];
    lp_t_ = t;
  }
  if (win_n_ == 0) return;  // a window starts with a gyro event
  if (!win_acc_) {
    for (int i = 0; i < 3; ++i) acc_min_[i] = acc_max_[i] = a[i];
    win_acc_ = true;
    return;
  }
  for (int i = 0; i < 3; ++i) {
    if (a[i] < acc_min_[i]) acc_min_[i] = a[i];
    if (a[i] > acc_max_[i]) acc_max_[i] = a[i];
    if (acc_max_[i] - acc_min_[i] > kStillAccelSpread) {  // the device moves: a new window
      still_ = false;
      window_reset();
      return;
    }
  }
}

// A window of kStillNs has ended still: its mean is the bias, moves it, or goes to the candidate
// that may replace it (motion_core.h).
void Core::window_end() {
  double mean[3];
  bool plausible = true, near = windows_ > 0, agrees = cand_n_ > 0;
  for (int i = 0; i < 3; ++i) {
    mean[i] = win_sum_[i] / win_n_;
    plausible = plausible && absd(mean[i]) < kBiasMax;
    near = near && absd(mean[i] - bias_[i]) < kTrackMax;
    agrees = agrees && absd(mean[i] - cand_[i]) < kTrackMax;
  }
  window_reset();
  still_ = plausible;
  if (!plausible) return;  // a turn
  if (windows_ == 0 || near) {
    const int n = windows_ + 1 < kTrackWindows ? windows_ + 1 : kTrackWindows;
    for (int i = 0; i < 3; ++i) bias_[i] += (mean[i] - bias_[i]) / n;
    ++windows_;
    cand_n_ = 0;
    return;
  }
  // Refused by the bias: the candidate's.
  if (!agrees) cand_n_ = 0;
  ++cand_n_;
  for (int i = 0; i < 3; ++i) cand_[i] += (mean[i] - cand_[i]) / cand_n_;
  int need = 2 * windows_ + 1;
  need = need < kReacquireMin ? kReacquireMin : need > kReacquireMax ? kReacquireMax : need;
  if (cand_n_ >= need) {
    for (int i = 0; i < 3; ++i) bias_[i] = cand_[i];
    windows_ = cand_n_;
    cand_n_ = 0;
    ++reacquired_;
  }
}

void Core::gyro(int64_t t, const float w[3]) {
  if (!finite3(w)) {  // a NaN or an infinity would poison the sums for the run: dropped
    ++dropped_;
    return;
  }
  ++events_;
  const double raw[3] = {w[0], w[1], w[2]};
  const int64_t dt = t - t_prev_;
  if (!anchored_ || dt <= 0 || dt > kGapNs) {
    ++gaps_;
    window_reset();
  } else {
    // The trapezoid over (t_prev, t], both ends less the bias as it is now, in the player's axes.
    const double sec = double(dt) * 1e-9;
    for (int p = 0; p < 3; ++p) {
      double rate = 0;
      for (int s = 0; s < 3; ++s)
        rate += kImuToPlayer[p][s] * ((w_prev_[s] + raw[s]) * 0.5 - bias_[s]);
      const double units = rate * sec * scale_[p] + frac_[p];
      const double whole = floor(units);
      frac_[p] = units - whole;
      whole_[p] += int64_t(whole);
    }
  }
  anchored_ = true;
  t_prev_ = t;
  for (int i = 0; i < 3; ++i) w_prev_[i] = raw[i];

  // The still window.
  if (win_n_ > 0) {
    for (int i = 0; i < 3; ++i) {
      const double lo = raw[i] < win_min_[i] ? raw[i] : win_min_[i];
      const double hi = raw[i] > win_max_[i] ? raw[i] : win_max_[i];
      if (hi - lo > kStillGyroSpread) {  // the device turns: a new window from this event
        still_ = false;
        window_reset();
        break;
      }
    }
  }
  if (win_n_ == 0) {
    win_t0_ = t;
    for (int i = 0; i < 3; ++i) win_sum_[i] = 0, win_min_[i] = win_max_[i] = raw[i];
  }
  for (int i = 0; i < 3; ++i) {
    win_sum_[i] += raw[i];
    if (raw[i] < win_min_[i]) win_min_[i] = raw[i];
    if (raw[i] > win_max_[i]) win_max_[i] = raw[i];
  }
  ++win_n_;
  if (t - win_t0_ >= kStillNs) window_end();
}

int Core::describe(char* out, size_t n, double rate_hz) const {
  int32_t sent[3];
  gravity_words(sent);
  return snprintf(out, n,
                  "gyro %.1f events/s, bias %+.5f %+.5f %+.5f rad/s (%s), %s, gravity %+.2f %+.2f "
                  "%+.2f m/s^2, angles yaw %+.3f pitch %+.3f roll %+.3f deg, gaps %llu, bias re-estimated %llu, dropped %llu, gravity sent %d %d %d",
                  rate_hz, bias_[0], bias_[1], bias_[2],
                  windows_ == 0 ? "not yet estimated" : "estimated", still_ ? "still" : "moving",
                  double(grav_[0]), double(grav_[1]), double(grav_[2]), degrees(0), degrees(1),
                  degrees(2), (unsigned long long)gaps_, (unsigned long long)reacquired_,
                  (unsigned long long)dropped_, int(sent[0]), int(sent[1]), int(sent[2]));
}

}  // namespace motion
