// ViceEditor - what tires throw up from the ground: dust, dirt, sand, grass, spray.
//
// The game keeps a record for each kind of ground, dry and wet (data/effects/
// vfxwheelinfo, 228 bytes each): an effect for a wheel that rolls, one for a
// wheel that slips, one for a burnout, and the speeds they begin and are full at.
// Read from the 1.0.2.1 executable (offline, 12-27): rolling 0x14095A300 and
// 0x14095B6A0, slipping 0x14095AA80 and 0x14095B490.
#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include "smoke.h"

namespace ve::dust {

constexpr size_t kRecord = 228;

struct Rule {
  uint32_t slip = 0, roll = 0, burn = 0;           // effect names, 0 = none
  float slipRange = 0, slipFrom = 0, slipFull = 0; // m to the camera, m/s of tire over ground
  float speedFrom = 0, speedFull = 0;              // slipping: m/s of the car
  float rollRange = 0, rollFrom = 0, rollFull = 0; // m, m/s
  float camFrom = 0, camFull = 0;                  // how steeply it is looked down on
};

// From the game's record. False: this isn't one as we know it.
inline bool parse(const uint8_t *p, Rule &r) {
  auto u = [&](size_t o) { uint32_t v; memcpy(&v, p + o, 4); return v; };
  auto f = [&](size_t o) { float v; memcpy(&v, p + o, 4); return v; };
  r = Rule{u(0x04), u(0x48), u(0x6C), f(0x08), f(0x0C), f(0x10), f(0x14), f(0x18), f(0x4C), f(0x50), f(0x54), f(0x58), f(0x5C)};
  for (float v : {r.slipRange, r.slipFrom, r.slipFull, r.speedFrom, r.speedFull, r.rollRange, r.rollFrom, r.rollFull, r.camFrom, r.camFull})
    if (!(v >= 0.f && v <= 10000.f)) return false;
  return r.slipFull > r.slipFrom && r.rollFull > r.rollFrom && r.slipRange > 0.f && r.rollRange > 0.f;
}

// Same as smoke::band, but safe where a record has both ends the same.
inline float part(float v, float from, float to) { return to > from ? smoke::band(v, from, to) : v >= to ? 1.f : 0.f; }

// Begins at the game's speed and ends a little under it, so that a car at just
// that speed doesn't make it stutter.
inline bool on(bool was, float v, float from) { return v >= (was ? from * 0.8f : from) && v > 0.05f; }

// Which way it is thrown, in degrees left of the car's nose: along l (x right,
// y ahead). Standing still: straight on.
inline float heading(float right, float ahead) {
  return right * right + ahead * ahead < 1e-4f ? 0.f : atan2f(-right, ahead) * 57.29578f;
}
// The tire over the ground, on the car's axes: rolling backward it is dragged
// ahead, spinning up it digs backward. radPerS: forward positive.
inline void sliding(float right, float ahead, float radPerS, float radius, float out[2]) {
  out[0] = right;
  out[1] = ahead - radPerS * radius;
}
// Cars: how much it backs up. Bikes: the game's two values for them.
struct Way { float a, b; };
inline Way way(bool bike, float right, float ahead) {
  const float n = sqrtf(right * right + ahead * ahead), d = n > 0.01f ? -ahead / n : 0.f; // 1 = straight back
  if (!bike) return {0.f, fmaxf(0.f, d)};
  return {smoke::unit(1.f - d), fabsf(d)};
}
// 0 seen level, 1 from above (the record says from where).
inline float camAngle(const Rule &r, float dx, float dy, float dz) { // from the camera to the tire
  const float n = sqrtf(dx * dx + dy * dy + dz * dz);
  return n > 0.01f ? part(-dz / n, r.camFrom, r.camFull) : 0.f;
}

} // namespace ve::dust
