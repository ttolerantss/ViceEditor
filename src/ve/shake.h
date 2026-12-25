// ViceEditor - handheld camera movement.
//
// Worked out from the clip's own time, so the same moment always gives the same
// picture: in the preview, paused, and in every pass of an export. (The game's
// SHAKE_CAM runs on its own clock, which an export slows to a crawl.)
#pragma once
#include <cmath>
#include <cstdint>

namespace ve::shake {

struct Offset { float right = 0, up = 0, pitch = 0, yaw = 0, roll = 0; }; // metres, degrees

inline float lattice(int32_t i, uint32_t seed) { // -1..1
  uint32_t h = uint32_t(i) * 374761393u + seed * 668265263u;
  h = (h ^ (h >> 13)) * 1274126177u;
  h ^= h >> 16;
  return float(h & 0xFFFFFFu) / float(0x7FFFFF) - 1.f;
}
inline float noise(float x, uint32_t seed) {
  const float f = floorf(x), k = x - f, e = k * k * k * (k * (k * 6.f - 15.f) + 10.f);
  const int32_t i = int32_t(f);
  const float a = lattice(i, seed), b = lattice(i + 1, seed);
  return a + (b - a) * e;
}
// Slow drift of the arms, with a quicker tremble on top.
inline float sway(float t, uint32_t seed) { return 0.75f * noise(t * 1.3f, seed) + 0.25f * noise(t * 4.7f, seed + 50u); }

// amount 0..1. Zoomed in, the same angle moves the picture more: it follows the field of view.
inline Offset at(float t, float amount, float fov) {
  Offset o;
  if (!(amount > 0.005f)) return o;
  const float turn = 2.2f * amount * fminf(1.5f, fmaxf(0.1f, fov / 50.f));
  o.pitch = turn * sway(t, 1);
  o.yaw = turn * sway(t, 2);
  o.roll = 1.2f * amount * sway(t, 3);
  o.right = 0.05f * amount * sway(t, 4);
  o.up = 0.05f * amount * sway(t, 5);
  return o;
}

} // namespace ve::shake
