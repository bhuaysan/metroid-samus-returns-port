// The app's time stretcher: the guest's sound played slower (or a little faster) at the same pitch,
// so that a guest below full speed leaves no gaps. It sits between the audio ring and the
// resampler and works at the ring's rate (32728 Hz). No Android header, so tests/app runs the very
// code on the host.
//
// Method (time-domain overlap-add with a search for the best overlap, written from the textbook
// principle): the samples are copied out as they came, and now and then the read position jumps by
// one "lag" L - back, to play L samples twice (slower), or ahead, to leave L out (faster). Over
// kOverlap samples the old continuation is crossfaded into the new one; L is the lag between
// kLagMin and kLagMax at which the two look most alike (normalised cross-correlation). With no
// jump the output is the input, bit for bit, so there is nothing to switch over: entering and
// leaving the stretch make no step.
//
// Ratio r = input samples consumed per output sample. It is steered by the fill: the samples ahead
// of the read position, here and in the ring. A slow PI controller on the smoothed fill, only
// while stretching; stretching begins when a callback finds less than it needs plus a margin,
// and ends when the sound has arrived at full speed for a second. A fill near running out lowers
// the ratio at once, past the controller: a long guest frame brings nothing for a while.
//
// Limit kRatioMin: below it the repeats are heard as a stutter or a buzz, and the guest is then
// slower than 36 VBlanks a second, a stop rather than a slow stretch (ASSUMPTION: 0.6 is where
// this is so; flips if play at 0.6 to 0.7 sounds worse than gaps). When the sound runs out, the
// sink fades out and the stretcher holds: silence until the fill is back (and, when it ran out
// again soon after, until the sound arrives fast enough for the limit), then one fade-in.
//
// Cost: a search is at most kSearchMacs (28416) multiplications and a jump writes kOverlap
// samples, so a callback of n input samples has at most n / kOverlap + 1 jumps: 3 at 655, 85000
// multiplications, besides copying the samples and at most the ring's 32 entries. On the
// development host, a jump in every callback: 35 us a callback on average (2026-12-23).
#pragma once

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace stretch {

constexpr uint32_t kRate = 32728;
constexpr uint32_t kFrame = 160;    // a ring entry
constexpr uint32_t kOverlap = 256;  // 7.8 ms
constexpr uint32_t kLagMin = 128;   // 3.9 ms
constexpr uint32_t kLagMax = 512;   // 15.6 ms
constexpr uint32_t kCoarse = 4;     // the search's first pass takes every 4th lag
constexpr uint32_t kSearchMacs =
    ((kLagMax - kLagMin) / kCoarse + 1) * (kOverlap / 2) * 2 + (2 * kCoarse - 1) * kOverlap * 2;
constexpr uint32_t kChunk = kOverlap;  // the most next() writes

constexpr float kRatioMin = 0.6f;   // above: "Limit"
constexpr float kRatioMax = 1.04f;  // to give back what the store holds beyond the ring
constexpr float kRatioBack = 0.67f; // held after two short runs: the arrival rate that ends it
// The controller, chosen with tests/app/sim_stretch on an RG DS run of 1147 s (p308, 2026-12-23;
// 285 s of it below 58 VBlanks a second). Fill counts are past what one callback takes (655 at
// the RG DS's 960 frames of 48000 Hz). Silence over that run and the delay's 95th percentile, by
// target margin: 1300: 0.8 %, 57 ms; 1600: 0.4 %, 68 ms; 2000: 0.2 %, 81 ms; without the
// stretcher 2.9 %, 42 ms. A guest frame of 55 to 70 ms about once a second asks for the depth.
constexpr uint32_t kOnMargin = 256;      // stretching begins below this
constexpr uint32_t kTargetMargin = 1600; // the fill held while stretching: 69 ms
constexpr uint32_t kStartMargin = 900;   // held, the sound comes back at this
constexpr uint32_t kLowSpan = 900;       // below this the ratio falls at once, towards kRatioMin
constexpr uint32_t kFullMargin = 450;    // the fill of a guest at full speed (the ring's 8: 625)
constexpr float kFullRate = 0.98f;       // arrivals over a second that are full speed
constexpr float kShortS = 0.3f;          // run out again this soon after a start: too slow
constexpr float kKp = 4.0f;              // ratio per second of fill error
constexpr float kKi = 4.0f;              // kKp^2 / 4: critically damped
constexpr float kTau = 0.2f;             // the fill's smoothing, seconds
constexpr uint32_t kAheadCap = 2400;     // 73 ms: the most it takes from the ring ahead of time
constexpr uint32_t kPlenty = 400;        // this far past the target the integrator starts over
constexpr uint32_t kFullRing = 6 * kFrame;
constexpr uint32_t kCapacity = 8192;   // power of two: history + the ring's 32 entries

class Stretcher {
 public:
  void reset() { *this = Stretcher(); }
  // Samples ahead of the read position, in the store.
  uint32_t ahead() const { return uint32_t(w_ - c_); }
  float ratio() const { return r_; }
  bool engaged() const { return engaged_; }
  bool held() const { return held_; }
  uint32_t jumps() const { return jumps_; }
  uint32_t holds() const { return holds_; }
  // Input samples played past: a repeat takes it back, sound dropped while held does not count.
  uint64_t position() const { return c_ - dropped_; }

  // Appends a ring entry (kFrame stereo samples). The caller keeps ahead() within kCapacity less
  // kLagMax + kOverlap of history (kAheadCap and the ring together are far below).
  void push(const int16_t* frame) {
    for (uint32_t i = 0; i < kFrame; ++i, ++w_) {
      const uint32_t at = uint32_t(w_) & (kCapacity - 1);
      x_[at * 2] = frame[i * 2], x_[at * 2 + 1] = frame[i * 2 + 1];
    }
  }

  // Once a callback, before it takes any sound. `ring`: unread samples in the ring; `need`: input
  // samples the callback takes at ratio 1; `arrived`: samples written to the ring so far (a
  // counter that wraps). False: held, the callback writes silence.
  bool steer(uint32_t ring, uint32_t need, uint32_t arrived) {
    const uint32_t fill = ring + ahead();
    const float dt = float(need) / float(kRate);
    since_ += dt;
    // The interval ending here belongs to the mode of the previous callback.
    // Count it once, before a release can start a new measurement.
    if (held_ || engaged_) win_in_ += arrived - arrived_, win_t_ += dt;
    arrived_ = arrived;
    if (held_) {
      // Test a full quarter second at each boundary. In between, include
      // the previous complete quarter so a refill can qualify sooner.
      if (win_t_ >= 0.25f) {
        prev_in_ = win_in_, prev_t_ = win_t_;
        win_in_ = 0, win_t_ = 0;
      }
      if (prev_t_ > 0) rate_ = float(prev_in_ + win_in_) / ((prev_t_ + win_t_) * float(kRate));
      keep_ = need + kStartMargin;
      if (fill < keep_ || (slow_ && rate_ < kRatioBack)) return false;
      held_ = false, since_ = 0;
      engage(fill);
    }
    const float target = float(need + kTargetMargin);
    // Not before the sound has once been ahead: a run's first callbacks find the ring filling.
    primed_ = primed_ || fill >= need + kOnMargin;
    if (!engaged_ && primed_ && fill < need + kOnMargin) engage(fill);
    if (engaged_) {
      smooth_ += (float(fill) - smooth_) * dt / (dt + kTau);
      const float e = (smooth_ - target) / float(kRate);
      integral_ += kKi * e * dt;
      // Well above the target there is no lag left to remember.
      if (integral_ > 0 || smooth_ >= target + float(kPlenty)) integral_ = 0;
      if (integral_ < kRatioMin - 1) integral_ = kRatioMin - 1;
      r_ = 1 + integral_ + kKp * e;
      if (r_ < kRatioMin) r_ = kRatioMin;
      if (r_ >= 0.997f) r_ = 1;
      if (fill < need + kLowSpan) {
        float low = kRatioMin + (1 - kRatioMin) * (float(fill) - float(need)) / float(kLowSpan);
        if (low < kRatioMin) low = kRatioMin;
        if (low < r_) r_ = low;
      }
      // Over when the sound has arrived at full speed for a second and the fill is that of full
      // speed again (not the target: a guest that only just keeps up never gets there).
      if (win_t_ >= 1.0f) {
        const bool full = float(win_in_) >= kFullRate * win_t_ * float(kRate);
        if (full && smooth_ >= float(need + kFullMargin))
          engaged_ = false, r_ = 1, integral_ = 0;
        win_in_ = 0, win_t_ = 0;
      }
    }
    if (!engaged_) {
      credit_ = 0;
      // What the store holds beyond the ring is delay: give it back.
      // Only while the ring is nearly full, the sign that the guest is not behind.
      const bool more = ring >= kFullRing &&
                        ahead() >= (r_ > 1 ? kOverlap + kLagMin : kLagMax + kOverlap);
      r_ = more ? kRatioMax : 1;
    }
    return true;
  }

  // The sound ran out (the guest runs and the callback is short).
  void ran_out() {
    if (held_ || !primed_) return;
    // Only a second shortage soon after recovery establishes a slow stream.
    slow_ = holds_ != 0 && since_ < kShortS;
    ++holds_;
    held_ = true, engaged_ = false, r_ = 1, credit_ = 0;
    rate_ = 0, win_in_ = 0, win_t_ = 0, prev_in_ = 0, prev_t_ = 0;
  }

  // While stretching the ring is emptied into the store, so that the guest does not wait for a
  // slot; pull(frame) copies one entry and returns true, or false when there is none. Held for a
  // slow arrival, the ring is emptied too (a full ring would stop the arrivals that are being
  // measured) and only the newest sound is kept. Stop at the entries already
  // waiting when the callback began. The producer may refill every slot we free.
  template <typename Pull>
  void take_ahead(Pull&& pull, uint32_t waiting) {
    int16_t f[kFrame * 2];
    if (held_) {
      for (uint32_t i = 0; i < waiting && pull(f); ++i) {
        push(f);
        if (ahead() > keep_) dropped_ += ahead() - keep_, c_ = w_ - keep_;
      }
    }
    while (engaged_ && ahead() < kAheadCap && pull(f)) push(f);
  }

  // The next samples to play into `out` (room for kChunk stereo samples); 0 when there are none.
  // `jump` false: copy only.
  template <typename Pull>
  uint32_t next(int16_t* out, Pull&& pull, bool jump) {
    int16_t f[kFrame * 2];
    if (ahead() == 0) {
      if (!pull(f)) return 0;
      push(f);
    }
    uint32_t n = 0;
    if (jump && fabsf(credit_) >= float(kThreshold)) n = splice(out, pull, credit_ > 0 ? -1 : 1);
    if (n == 0) {
      n = ahead() < kFrame ? ahead() : kFrame;
      for (uint32_t i = 0; i < n; ++i, ++c_) get(c_, out + i * 2);
    }
    credit_ += (1 - r_) * float(n);
    return n;
  }

 private:
  static constexpr uint32_t kThreshold = 192;  // a jump when this much is owed

  void engage(uint32_t fill) {
    engaged_ = true, smooth_ = float(fill), integral_ = 0;
    win_in_ = 0, win_t_ = 0;
  }

  void get(uint64_t p, int16_t* s) const {
    const uint32_t at = uint32_t(p) & (kCapacity - 1);
    s[0] = x_[at * 2], s[1] = x_[at * 2 + 1];
  }
  int32_t mono(uint64_t p) const {
    const uint32_t at = uint32_t(p) & (kCapacity - 1);
    return (int32_t(x_[at * 2]) + x_[at * 2 + 1]) >> 1;
  }
  // How alike the sound at the read position and `lag` away from it is (larger: more).
  float score(uint32_t lag, int dir, uint32_t step) const {
    const uint64_t b = dir < 0 ? c_ - lag : c_ + lag;
    int64_t xy = 0, yy = 1;
    for (uint32_t i = 0; i < kOverlap; i += step) {
      const int32_t a = mono(c_ + i), y = mono(b + i);
      xy += int64_t(a) * y, yy += int64_t(y) * y;
    }
    return float(double(xy) / sqrt(double(yy)));
  }

  // Writes kOverlap samples that lead from the read position to `dir` * lag from it, or 0 when
  // there is not the history or the sound ahead for it.
  template <typename Pull>
  uint32_t splice(int16_t* out, Pull&& pull, int dir) {
    int16_t f[kFrame * 2];
    const uint32_t want = dir < 0 ? kOverlap : kOverlap + kLagMin;
    while (ahead() < want && pull(f)) push(f);
    if (ahead() < want) return 0;
    uint32_t top = kLagMax;
    if (dir < 0) {  // the history kept behind the read position
      const uint64_t kept = w_ > kCapacity ? c_ - (w_ - kCapacity) : c_;
      if (kept < top) top = uint32_t(kept);
    } else if (ahead() - kOverlap < top) {
      top = ahead() - kOverlap;
    }
    if (top < kLagMin) return 0;
    uint32_t best = kLagMin;
    float high = -1e30f;
    for (uint32_t l = kLagMin; l <= top; l += kCoarse) {
      const float s = score(l, dir, 2);
      if (s > high) high = s, best = l;
    }
    const uint32_t lo = best > kLagMin + kCoarse - 1 ? best - (kCoarse - 1) : kLagMin;
    const uint32_t hi = best + kCoarse - 1 < top ? best + kCoarse - 1 : top;
    high = -1e30f;
    for (uint32_t l = lo; l <= hi; ++l) {
      const float s = score(l, dir, 1);
      if (s > high) high = s, best = l;
    }
    const uint64_t to = dir < 0 ? c_ - best : c_ + best;
    for (uint32_t i = 0; i < kOverlap; ++i) {
      int16_t a[2], b[2];
      get(c_ + i, a), get(to + i, b);
      for (int k = 0; k < 2; ++k)
        out[i * 2 + k] = int16_t((int32_t(a[k]) * int32_t(kOverlap - i) + int32_t(b[k]) * int32_t(i)) /
                                 int32_t(kOverlap));
    }
    c_ = to + kOverlap;
    credit_ += float(dir) * float(best);
    ++jumps_;
    return kOverlap;
  }

  int16_t x_[kCapacity * 2] = {};
  uint64_t w_ = 0, c_ = 0, dropped_ = 0;
  float r_ = 1, credit_ = 0, smooth_ = 0, integral_ = 0;
  bool engaged_ = false, held_ = false, slow_ = false, primed_ = false;
  uint32_t prev_in_ = 0;
  float prev_t_ = 0;
  float since_ = 0, rate_ = 0, win_t_ = 0;
  uint32_t win_in_ = 0, arrived_ = 0, jumps_ = 0, keep_ = 0, holds_ = 0;
};

}  // namespace stretch
