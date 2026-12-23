// ViceEditor - timeline rules with nothing of the game in them: where [ and ]
// stop, and what a press on the timeline takes hold of.
#pragma once
#include <cmath>
#include <vector>
#include "project.h"

namespace ve::timeline {

// The next stop from t in direction dir (+1 / -1): a keyframe in the kept part,
// or its start or end. False when there is none left: on to the next clip.
inline bool nextStop(const std::vector<Keyframe> &keys, float t, float start, float end, int dir, float &stop) {
  const float eps = 2e-3f;
  bool found = false;
  auto offer = [&](float at) {
    if ((at - t) * float(dir) <= eps) return;
    if (!found || (at - stop) * float(dir) < 0.f) stop = at;
    found = true;
  };
  offer(start);
  offer(end);
  for (const Keyframe &k : keys)
    if (k.t > start && k.t < end) offer(k.t);
  return found;
}

enum class Part { None, Playhead, Start, End, Key };

const float kRuler = 14.f; // the strip above the track: always the playhead's, as its head is up there

// A press at x, y on a track at tx, ty (w by h) for a recording dur long.
inline Part partAt(const std::vector<Keyframe> &keys, float start, float end, float dur, float tx, float ty, float w, float h,
                   float x, float y, int &key) {
  if (x < tx - 16.f || x >= tx + w + 16.f || y < ty - kRuler || y >= ty + h + 10.f) return Part::None;
  if (y < ty) return Part::Playhead;
  const float in = tx + w * start / dur, out = tx + w * end / dur;
  if (x >= in - 14.f && x <= in + 1.f) return Part::Start; // the handles sit outside the kept part
  if (x <= out + 14.f && x >= out - 1.f) return Part::End;
  key = -1;
  if (fabsf(y - ty - h * 0.5f) > 11.f) return Part::Playhead; // above or below the diamonds
  float best = 9.f;
  for (size_t i = 0; i < keys.size(); ++i) {
    float d = fabsf(tx + w * keys[i].t / dur - x);
    if (d < best) { best = d; key = int(i); }
  }
  return key >= 0 ? Part::Key : Part::Playhead;
}

} // namespace ve::timeline
