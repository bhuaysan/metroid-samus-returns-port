// Aiming by motion, the app's pure half: the RG DS's gyroscope events become the accumulated turn
// angles of the boundary's input sample (runtime/shared/boundary.h, "Motion": yaw, pitch, roll in
// the player's axes, boundary::kGyroUnitsPerDegree units, each wrapping modulo 2^32). No Android
// header: the sensor thread feeds it the events' timestamps and values, the host test
// (tests/app/t_motion.cpp) synthetic streams.
//
// Integration: each gyro event's rate (rad/s, the sensor's axes) less the bias, mapped into the
// player's axes (kImuToPlayer), is integrated over the time since the event before by the trapezoid
// rule, on the events' own timestamps (ns), never the time they arrive. Two events further apart
// than kGapNs (a pause, a stall of the sensor HAL), or a time that does not go forward, are not
// integrated: the later one only re-anchors the time. No dead zone and no low-pass filter on the
// output: the angles follow the device's turn. Each axis sums in double units with the fraction
// below one unit carried into the next event (never truncated away) and the whole units in an
// int64; the sample's word is that int64 modulo 2^32.
//
// Bias: the gyroscope at rest reads a rate the driver does not remove. The events are cut into
// still windows of kStillNs: a window ends early (and a new one starts at the event that ended it)
// when any gyro axis spreads by more than kStillGyroSpread or any accelerometer axis by more than
// kStillAccelSpread within it. A window that lasts kStillNs gives its mean rate. Only a mean below
// kBiasMax on every axis can be a bias (a faster one is a turn). The first such window is the
// bias; after it, a window whose mean is within kTrackMax of the bias on every axis moves the bias
// towards it as a running mean of the last kTrackWindows windows (a slow moving average), and
// counts as the bias's support. Before the first window ends the bias is 0.
// Re-estimating: a bias can be wrong (a slow steady turn during the first window, a step of the
// sensor's offset), and then every still window is refused by kTrackMax. Refused windows that
// could be a bias and agree with each other within kTrackMax are a candidate; once the candidate
// has more windows than twice the bias's support (at least kReacquireMin, at most kReacquireMax)
// it becomes the bias. So a bias with little support (the bad first window) is replaced within a
// few seconds of rest, a well-supported one only after long agreement (a slow steady yaw is not
// eaten at once), and none is kept for the whole run.
//
// Gravity: every accelerometer event (m/s^2, the sensor's axes) goes through a first-order
// low-pass on the events' own timestamps, alpha = tau / (tau + dT) with tau the time constant,
// dT the time since the event before; the first event after the start or a re-anchor is taken as
// it is. The result, in boundary::kGravityUnitsPerG units (1 g taken as 9.81 m/s^2), rounded to
// the nearest and held within +-boundary::kGravityMax, is the sample's gravity (boundary.h,
// "Motion"); before the first event, or with enable off, it is 0 on every axis: "no gravity". The
// IMU's axes are the lower panel's (kImuToPlayer's ASSUMPTION below), which is the frame the
// sample's gravity is in, so the vector is passed on in the sensor's own axes and sense.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace motion {

// ASSUMPTION: gyroscope events report rotation around the device's local X, Y and Z axes in
// rad/s, positive counter-clockwise, and timestamps in nanoseconds that increase monotonically;
// flips if the sensor thread's events use another convention.
//
// ASSUMPTION: the IMU's axes are the lower panel's natural Android frame (X right, Y up the
// screen, Z out of the screen) and the player holds the lower half as a 3DS's, its screen facing
// up towards them; then turning left (counter-clockwise from above) is +Z, the top edge coming
// towards the player (the view looks up) is +X and the right side going down is +Y: yaw = wz,
// pitch = wx, roll = wy. Flips if turning the device left turns the view right (then yaw = -wz and
// roll = -wy, the other proper rotation); this table is the one place to change.
// Rows: the player's yaw, pitch, roll; columns: the sensor's X, Y, Z.
constexpr int kImuToPlayer[3][3] = {{0, 0, 1}, {1, 0, 0}, {0, 1, 0}};

constexpr int64_t kGapNs = 50'000'000;     // a longer gap between gyro events is not integrated
constexpr int64_t kStillNs = 500'000'000;  // a still window's length
// ASSUMPTION: the RG DS's gyro noise at rest spreads less than 0.03 rad/s and its accelerometer's
// less than 0.5 m/s^2 within half a second; flips if the "motion:" line never reports a bias on a
// device lying still (then these are too tight).
constexpr double kStillGyroSpread = 0.03;   // rad/s, max - min of one axis within a window
constexpr double kStillAccelSpread = 0.5;   // m/s^2, the same for the accelerometer
// ASSUMPTION: the RG DS gyro's offset at rest is below 0.03 rad/s on every axis; flips if the
// "motion:" line at rest never says "estimated" (then raise it).
constexpr double kBiasMax = 0.03;           // rad/s: a window's mean above it is a turn, never bias
constexpr double kTrackMax = 0.01;          // rad/s: a later window's mean further off is a turn
constexpr int kTrackWindows = 20;           // the running mean's length (10 s of stillness)
constexpr int kReacquireMin = 4;            // windows (2 s) a candidate needs at the least
constexpr int kReacquireMax = 120;          // and at the most (60 s)
// The gravity's low-pass time constant: a design decision. Short against a per-frame correction
// and long against the sensor's event spacing, so that the guest's one read a frame gets a mean,
// not one noisy event.
constexpr int64_t kGravityTauNs = 50'000'000;
constexpr double kStandardGravity = 9.81;   // m/s^2 per g, the gravity unit's scale

struct Config {
  bool enable = true;   // false: the angles stay 0
  int sens_pct = 100;   // the turn given per turn of the device, percent (100: as it turns)
  uint32_t invert = 0;  // bit 0 yaw, bit 1 pitch: that axis turns the other way
};

class Core {
 public:
  explicit Core(const Config& cfg);
  // A gyroscope event: its timestamp (ns) and rates (rad/s, sensor axes X, Y, Z).
  void gyro(int64_t t_ns, const float w[3]);
  // An accelerometer event (m/s^2, sensor axes): stillness and the gravity it reports.
  void accel(int64_t t_ns, const float a[3]);
  // The next gyro event only re-anchors the time (the sensors were off: a pause).
  void reanchor();

  // The player axis' (0 yaw, 1 pitch, 2 roll) accumulated angle, the sample's word.
  uint32_t angle(int axis) const { return uint32_t(uint64_t(whole_[axis])); }
  // The same in degrees, not wrapped (the log line).
  double degrees(int axis) const;
  bool biased() const { return windows_ > 0; }
  const double* bias() const { return bias_; }   // rad/s, sensor axes
  const float* gravity() const { return grav_; }  // the last accelerometer event
  // The sample's gravity words (x, y, z), low-passed, in boundary::kGravityUnitsPerG units; all
  // 0 before the first accelerometer event since the start or the last reanchor().
  void gravity_words(int32_t out[3]) const;
  uint64_t gyro_events() const { return events_; }
  uint64_t gaps() const { return gaps_; }  // gyro events that only re-anchored (the first too)
  bool still() const { return still_; }    // the last window ended still
  uint64_t reacquired() const { return reacquired_; }
  // Events with a NaN or an infinite value, dropped as if they had not come (a gyro event's gap
  // then spans it: the next one is integrated from the event before, or re-anchors past kGapNs).
  uint64_t dropped() const { return dropped_; }

  // The "motion:" log line's text after its prefix, given the gyro events a second.
  int describe(char* out, size_t n, double rate_hz) const;

 private:
  void window_reset();
  void window_end();

  Config cfg_;
  double scale_[3];  // units per rad, the sensitivity and the inversion applied, per player axis
  bool anchored_ = false;
  int64_t t_prev_ = 0;
  double w_prev_[3] = {0, 0, 0};  // the rate of the event before, raw (sensor axes)
  double frac_[3] = {0, 0, 0};    // the carried fraction, [0, 1) units
  int64_t whole_[3] = {0, 0, 0};  // the whole units
  double bias_[3] = {0, 0, 0};
  int windows_ = 0;  // still windows taken into the bias since it was set: its support
  bool still_ = false;
  double cand_[3] = {0, 0, 0};  // the candidate bias: the mean of cand_n_ agreeing refused windows
  int cand_n_ = 0;
  uint64_t reacquired_ = 0;  // times a candidate replaced the bias
  float grav_[3] = {0, 0, 0};
  bool lp_on_ = false;            // the low-pass holds a value
  int64_t lp_t_ = 0;              // the time of its last event
  double lp_[3] = {0, 0, 0};      // the low-passed gravity, m/s^2, sensor axes
  uint64_t events_ = 0, gaps_ = 0, dropped_ = 0;
  // The still window under way.
  int64_t win_t0_ = 0;
  int win_n_ = 0;
  double win_sum_[3], win_min_[3], win_max_[3];
  bool win_acc_ = false;
  double acc_min_[3], acc_max_[3];
};

}  // namespace motion
