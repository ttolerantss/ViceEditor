// ViceEditor - what a wheel's smoke effect is told.
//
// As the game's own wheel code does it (0x140959D90 and 0x14095C0B0), with the
// numbers its wheel effects file gives for wheel_burnout_hard on asphalt:
//  * it sits at the wheel's middle and faces backwards;
//  * its size is the wheel's radius, half a meter at most. At size 1 it was twice
//    as big and blew forward: not the smoke the game makes;
//  * width is the tire's own over that size;
//  * the tire's heat comes in three bands: 100-130, 120-150 and 140-170 degrees;
//  * slip is full at 3 m/s, speed at 1 m/s.
#pragma once
#include <cmath>

namespace ve::smoke {

struct Inputs { float width, temp, temp2, temp3, slip, speed; };

inline float unit(float v) { return v < 0.f ? 0.f : v > 1.f ? 1.f : v; }
inline float band(float v, float from, float to) { return unit((v - from) / (to - from)); }

constexpr float kStart = 100.f, kFull = 170.f; // degrees: it begins to smoke, it smokes most
constexpr float kMid = 135.f;                  // already at it when the clip begins

// Degrees. The clip doesn't hold the tire's heat; a full burnout takes it from
// the first wisp to the thickest in three seconds.
inline float heat(float now, float slip, float dt) {
  return fminf(kFull, now + unit(slip / 15.f) * dt * (kFull - kStart) / 3.f);
}
// What a tire starts at. since: seconds from when it last smoked, < 0 = never.
inline float begin(float last, float since, float t) {
  if (since >= 0.f && since < 2.f) return fmaxf(kStart, last - since * 15.f);
  return t < 0.3f ? kMid : kStart;
}

inline float size(float radius) { return fminf(radius, 0.5f); }
inline Inputs inputs(float degrees, float slip, float ground, float tire, float size) {
  return {size > 0.f ? unit(tire) / size : 1.f, band(degrees, 100.f, 130.f), band(degrees, 120.f, 150.f),
          band(degrees, 140.f, 170.f),          band(slip, 1.f, 3.f),        band(ground, 0.1f, 1.f)};
}

} // namespace ve::smoke
