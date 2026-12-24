// ViceEditor - where a recorded car left rubber on the road.
//
// Replayed cars are placed, not driven, so the game's wheels never feel a slide
// and leave nothing. The marks are worked out once from the recording instead:
// how each tyre moved over the ground against how fast it turned. The same clip
// always gives the same marks, so they can be laid again after scrubbing back.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <vector>
#include "clip.h"

namespace ve::tyremarks {

struct Mark { float t, a[3], b[3], strength; }; // from a to b, laid by time t; strength 0..1

constexpr float kBegin = 4.0f, kEnd = 2.5f; // m/s of tyre over the road: a slide begins, and is over
constexpr float kStep = 0.5f;               // metres a mark; the game takes 0.1 to 10
constexpr float kPatch = 0.36f;             // length of the patch from spinning on the spot
constexpr int kPatches = 3;                 // laid over each other at most, darker each time

// The car's own axes in the world (rotation as recorded: pitch, roll, yaw).
struct Axes { float x[3], y[3], z[3]; };
inline Axes axesOf(const float rot[3]) {
  const float d = 0.01745329252f, p = rot[0] * d, r = rot[1] * d, w = rot[2] * d;
  const float sp = sinf(p), cp = cosf(p), sr = sinf(r), cr = cosf(r), sw = sinf(w), cw = cosf(w);
  return {{cw * cr - sw * sp * sr, sw * cr + cw * sp * sr, -cp * sr},
          {-sw * cp, cw * cp, sp},
          {cw * sr + sw * sp * cr, sw * sr - cw * sp * cr, cp * cr}};
}

// touch: where the tyre meets the road, on the car's axes. spinAt: rad/s of the
// wheel at a time, false where none was recorded. steers: a front wheel, whose
// heading isn't known, so only spinning and locking up count.
inline void wheel(const Clip &c, uint32_t id, const float touch[3], float radius, bool steers,
                  const std::function<bool(float, float &)> &spinAt, std::vector<Mark> &out) {
  bool sliding = false, have = false;
  float last[3] = {}, lastT = 0, from[3] = {}, peak = 0, stillFor = 0;
  int patches = 0;
  auto stop = [&] { sliding = false; peak = 0; stillFor = 0; };
  for (const ClipFrame &f : c.frames) {
    const Sample *s = nullptr;
    for (const Sample &q : f.samples)
      if (q.entity == id) { s = &q; break; }
    float spin = 0;
    if (!s || !spinAt(f.t, spin)) { have = false; stop(); continue; }
    const Axes ax = axesOf(s->rot);
    float at[3];
    for (int i = 0; i < 3; ++i) at[i] = s->pos[i] + ax.x[i] * touch[0] + ax.y[i] * touch[1] + ax.z[i] * touch[2];
    const float dt = f.t - lastT;
    float d[3], moved = 0;
    for (int i = 0; i < 3; ++i) { d[i] = at[i] - last[i]; moved += d[i] * d[i]; }
    moved = sqrtf(moved);
    const bool ok = have && dt > 0.001f && dt < 0.3f && moved < 100.f * dt; // not a jump cut
    for (int i = 0; i < 3; ++i) last[i] = at[i];
    lastT = f.t;
    have = true;
    if (!ok) { stop(); continue; }
    float along = 0, side = 0;
    for (int i = 0; i < 3; ++i) { along += d[i] * ax.y[i] / dt; side += d[i] * ax.x[i] / dt; }
    const float turn = spin * radius;
    const float slip = steers ? fabsf(fabsf(turn) - hypotf(along, side)) : hypotf(turn - along, side);
    if (slip < (sliding ? kEnd : kBegin)) {
      stop();
      continue;
    }
    if (!sliding) {
      sliding = true;
      for (int i = 0; i < 3; ++i) from[i] = at[i];
      patches = 0;
    }
    peak = fmaxf(peak, slip);
    stillFor += dt;
    float gone = 0;
    for (int i = 0; i < 3; ++i) gone += (at[i] - from[i]) * (at[i] - from[i]);
    gone = sqrtf(gone);
    const float strength = fminf(1.f, 0.3f + 0.7f * (peak - kEnd) / 8.f);
    if (gone >= kStep) {
      Mark m{f.t, {from[0], from[1], from[2]}, {at[0], at[1], at[2]}, strength};
      out.push_back(m);
      for (int i = 0; i < 3; ++i) from[i] = at[i];
      peak = slip;
      stillFor = 0;
      patches = 0;
    } else if (stillFor >= 0.4f && patches < kPatches) { // spinning on the spot
      Mark m{f.t, {}, {}, strength * 0.6f};
      for (int i = 0; i < 3; ++i) {
        m.a[i] = at[i] - ax.y[i] * kPatch * 0.5f;
        m.b[i] = at[i] + ax.y[i] * kPatch * 0.5f;
      }
      out.push_back(m);
      ++patches;
      stillFor = 0;
    }
  }
}

inline void sort(std::vector<Mark> &m) {
  std::stable_sort(m.begin(), m.end(), [](const Mark &a, const Mark &b) { return a.t < b.t; });
}

// What to do this tick: marks [first, last) to lay, after wiping if asked.
struct Layer {
  size_t laid = 0;   // how many are on the road
  float quiet = 0;   // wall seconds until laying goes on after a wipe
  struct Step { bool wipe = false; size_t first = 0, last = 0; };
  Step step(const std::vector<Mark> &m, float t, float dt, size_t most) {
    Step s;
    quiet = fmaxf(0.f, quiet - dt);
    if (laid && m[laid - 1].t > t + 0.001f) { // gone back: those aren't there yet
      s.wipe = true;
      laid = 0;
      quiet = 0.15f; // the game removes them on its next update, and the hand may still be scrubbing
      return s;
    }
    if (quiet > 0.f) return s;
    s.first = laid;
    while (laid < m.size() && laid - s.first < most && m[laid].t <= t) ++laid;
    s.last = laid;
    return s;
  }
};

} // namespace ve::tyremarks
