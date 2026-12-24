// ViceEditor - how a clip runs on film: speed ramps, fades and crossfades.
// Nothing of the game in here.
#pragma once
#include <algorithm>
#include <cmath>
#include <vector>
#include "project.h"

namespace ve::film {

const float kSlowest = 0.05f, kFastest = 2.f;
inline float legal(float speed) { return fminf(kFastest, fmaxf(kSlowest, speed)); }

// The playback speed at clip time t: the clip's own, or with speed points,
// eased from each to the next and held before the first and after the last.
inline float speedAt(const ProjectClip &c, float t) {
  const std::vector<SpeedPoint> &r = c.ramp;
  if (r.empty()) return fmaxf(kSlowest, c.speed);
  if (t <= r.front().t) return legal(r.front().speed);
  for (size_t i = 1; i < r.size(); ++i)
    if (t < r[i].t) {
      float k = (t - r[i - 1].t) / fmaxf(1e-4f, r[i].t - r[i - 1].t);
      k = k * k * (3.f - 2.f * k);
      return legal(r[i - 1].speed + (r[i].speed - r[i - 1].speed) * k);
    }
  return legal(r.back().speed);
}

inline int speedPointAt(const ProjectClip &c, float t, float tolerance = 0.05f) {
  for (size_t i = 0; i < c.ramp.size(); ++i)
    if (fabsf(c.ramp[i].t - t) <= tolerance) return int(i);
  return -1;
}
inline void sortSpeedPoints(ProjectClip &c) {
  std::stable_sort(c.ramp.begin(), c.ramp.end(), [](const SpeedPoint &a, const SpeedPoint &b) { return a.t < b.t; });
}

// One stretch of a clip laid out on film: film seconds from its start against
// clip time. The timeline, the picture and the sound all go by this, so they
// agree to the sample.
class Warp {
public:
  Warp() = default;
  Warp(const ProjectClip &c, float from, float to) : from_(from), to_(fmaxf(from, to)), speed_(fmaxf(kSlowest, c.speed)) {
    if (c.ramp.empty()) return;
    const int n = std::max(1, int(ceil((double(to_) - from_) / 0.01)));
    step_ = (double(to_) - from_) / n;
    film_.resize(size_t(n) + 1, 0.0);
    for (int i = 0; i < n; ++i) film_[size_t(i) + 1] = film_[size_t(i)] + step_ / speedAt(c, float(from_ + (i + 0.5) * step_));
  }
  double length() const { return film_.empty() ? (double(to_) - from_) / speed_ : film_.back(); }
  // Clip time after `film` seconds, and the other way round; both stay in the stretch.
  double clipAt(double film) const {
    if (film <= 0.0) return from_;
    if (film >= length()) return to_;
    if (film_.empty()) return from_ + film * speed_;
    const size_t i = size_t(std::upper_bound(film_.begin(), film_.end(), film) - film_.begin()); // 1..n
    return from_ + (double(i - 1) + (film - film_[i - 1]) / (film_[i] - film_[i - 1])) * step_;
  }
  double filmAt(double clip) const {
    if (clip <= from_) return 0.0;
    if (clip >= to_) return length();
    if (film_.empty()) return (clip - from_) / speed_;
    const double at = (clip - from_) / step_;
    const size_t i = std::min(size_t(at), film_.size() - 2);
    return film_[i] + (at - double(i)) * (film_[i + 1] - film_[i]);
  }

private:
  float from_ = 0.f, to_ = 0.f, speed_ = 1.f;
  double step_ = 0.0;
  std::vector<double> film_; // empty: one speed throughout
};

// How bright (and loud) it is `at` seconds into a clip `len` long: 0 black, 1 full.
inline float fadeGain(double at, double len, float in, float out) {
  if (in + out > len && in + out > 0.f) { // too long together: both shorter
    const float k = float(len) / (in + out);
    in *= k;
    out *= k;
  }
  double g = 1.0;
  if (in > 0.f) g = std::min(g, at / in);
  if (out > 0.f) g = std::min(g, (len - at) / out);
  return float(std::max(0.0, std::min(1.0, g)));
}

// The crossfade between two clips: never over more than half of either, so the
// ones at a clip's two ends don't meet.
inline float crossLength(float want, double a, double b) {
  return want <= 0.f ? 0.f : float(std::max(0.0, std::min(double(want), std::min(a, b) * 0.5)));
}

} // namespace ve::film
