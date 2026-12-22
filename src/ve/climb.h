// ViceEditor - getting in and out of vehicles.
//
// While someone climbs out (or in), the game already (still) counts them as in
// the vehicle and reports the vehicle's position as theirs; only their heading
// is their own. Played back that way they sat in the seat, legs through the
// door, and popped up beside the car at the end. These find those moments, so
// playback can take the person out of the seat and move them along.
#pragma once
#include <algorithm>
#include <cmath>
#include <vector>
#include "clip.h"

namespace ve::climb {

struct Climb {
  size_t first = 0, last = 0; // frames counted as in the vehicle but really climbing
  bool out = true;            // out: ends on foot at last + 1; else: starts on foot at first - 1
  float t0 = 0, t1 = 0;       // from the seat to on foot, or the other way round
  float foot[3] = {};         // where they stand
  uint16_t vehicle = 0xFFFF;
};

inline const Sample *sampleOf(const Clip &c, size_t f, uint32_t id) {
  if (f >= c.frames.size()) return nullptr;
  for (const Sample &s : c.frames[f].samples)
    if (s.entity == id) return &s;
  return nullptr;
}
inline bool riding(const Sample *s) { return s && (s->flags & kSampleInVehicle) && s->vehicle != 0xFFFF; }
inline float turn(float a, float b) { return fmodf(a - b + 900.f, 360.f) - 180.f; } // a - b in -180..180

// Where someone is relative to the vehicle: heading, and place when recorded.
inline bool relative(const Clip &c, size_t f, uint32_t id, float &heading, float pos[3]) {
  const Sample *p = sampleOf(c, f, id);
  if (!riding(p)) return false;
  const Sample *v = sampleOf(c, f, p->vehicle);
  if (!v) return false;
  heading = turn(p->rot[2], v->rot[2]);
  const float h = v->rot[2] * 0.0174532925f, dx = p->pos[0] - v->pos[0], dy = p->pos[1] - v->pos[1];
  pos[0] = dx * cosf(h) + dy * sinf(h);
  pos[1] = -dx * sinf(h) + dy * cosf(h);
  pos[2] = p->pos[2] - v->pos[2];
  return true;
}

inline std::vector<Climb> find(const Clip &c, uint32_t id) {
  std::vector<Climb> found;
  constexpr int kRef = 90, kMost = 150, kGap = 3; // frames
  for (size_t f = 0; f + 1 < c.frames.size(); ++f) {
    const Sample *a = sampleOf(c, f, id), *b = sampleOf(c, f + 1, id);
    if (!a || !b || riding(a) == riding(b)) continue;
    const bool out = riding(a);
    const Sample *in = out ? a : b, *on = out ? b : a;
    if (on->flags & kSampleInVehicle) continue; // still in one, only not a recorded one
    const long long edge = out ? (long long)(f) : (long long)(f) + 1, dir = out ? -1 : 1;
    // How they sit once settled: the farthest frame of this ride within reach.
    long long ref = edge;
    float h0 = 0, p0[3] = {}, h = 0, p[3];
    for (long long g = edge; g >= 0 && g < (long long)(c.frames.size()) && (g - edge) * dir <= kRef; g += dir) {
      if (!relative(c, size_t(g), id, h, p)) break;
      ref = g;
      h0 = h;
      std::copy(p, p + 3, p0);
    }
    if (ref == edge) continue;
    long long far_ = edge - dir;
    int calm = 0;
    for (long long g = edge; g != ref && (g - edge) * dir <= kMost && calm <= kGap; g += dir) {
      if (!relative(c, size_t(g), id, h, p)) break;
      const float d = fabsf(p[0] - p0[0]) + fabsf(p[1] - p0[1]) + fabsf(p[2] - p0[2]);
      if (fabsf(turn(h, h0)) > 6.f || d > 0.15f) {
        far_ = g;
        calm = 0;
      } else {
        ++calm;
      }
    }
    if (far_ == edge - dir) continue;
    Climb k;
    k.out = out;
    k.first = size_t(out ? far_ : edge);
    k.last = size_t(out ? edge : far_);
    k.t0 = c.frames[out ? k.first : k.first - 1].t;
    k.t1 = c.frames[out ? k.last + 1 : k.last].t;
    std::copy(on->pos, on->pos + 3, k.foot);
    k.vehicle = in->vehicle;
    found.push_back(k);
  }
  return found;
}

inline const Climb *at(const std::vector<Climb> &list, float t) {
  for (const Climb &k : list)
    if (t >= k.t0 && t < k.t1) return &k;
  return nullptr;
}

// 0 in the seat .. 1 on foot
inline float outside(const Climb &k, float t) {
  float u = k.t1 > k.t0 ? (t - k.t0) / (k.t1 - k.t0) : 1.f;
  u = u < 0.f ? 0.f : (u > 1.f ? 1.f : u);
  if (!k.out) u = 1.f - u;
  return u * u * (3.f - 2.f * u);
}

} // namespace ve::climb
