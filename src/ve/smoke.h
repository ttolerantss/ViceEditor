// ViceEditor - what a wheel's smoke effect is told.
//
// The game's own wheel code gives its friction and burnout effects the inputs
// width, temp, temp2, temp3, slip, speed and bike (0x14095C0B0), each 0 to 1.
// The three temps are bands of the tyre's heat, one after the other. We used
// to send "temperature" and "burnout", which it never does: no smoke showed.
#pragma once

namespace ve::smoke {

struct Inputs { float width, temp, temp2, temp3, slip, speed; };

inline float unit(float v) { return v < 0.f ? 0.f : v > 1.f ? 1.f : v; }

constexpr float kWarm = 0.5f; // a tyre that starts to smoke is warm already
// Heat, 0 to 1: a full burnout gets there in a second and a half.
inline float heat(float now, float slip, float dt) { return unit(now + unit(slip / 15.f) * dt / 3.f); }

inline Inputs inputs(float heat, float slip, float ground) {
  return {1.f, unit(heat * 3.f), unit(heat * 3.f - 1.f), unit(heat * 3.f - 2.f), unit(slip / 15.f), unit(ground / 30.f)};
}

} // namespace ve::smoke
