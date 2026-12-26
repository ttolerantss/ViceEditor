// ViceEditor - leaving a stand-in where it already is.
//
// Placing an entity is a teleport to the game, even to the spot it stands on.
// Cars were placed again every tick, parked ones too, and in deviant.mp4 their
// chrome and lamps flipped between two reflections at random while the houses
// beside them held still. So: placed when the recording moves it, or when the
// game did; otherwise left alone.
#pragma once
#include <cmath>

namespace ve::stay {

struct Put {
  bool have = false;
  float want[6] = {}; // the place and turn last asked for
  float is[6] = {};   // what the game said right after
};

inline float turnOff(float a, float b) { return fabsf(remainderf(a - b, 360.f)); }

// Near enough to not be seen: half a millimetre, a hundredth of a degree.
inline bool same(const float *a, const float *b) {
  for (int i = 0; i < 3; ++i)
    if (!(fabsf(a[i] - b[i]) < 0.0005f)) return false;
  for (int i = 3; i < 6; ++i)
    if (!(turnOff(a[i], b[i]) < 0.01f)) return false;
  return true;
}

// want: where it should be; now: where the game has it.
inline bool put(const Put &p, const float *want, const float *now) { return p.have && same(p.want, want) && same(p.is, now); }

} // namespace ve::stay
