// ViceEditor - timeline rules with nothing of the game in them: where [ and ]
// stop, what a press on the timeline takes hold of, zooming and snapping.
#pragma once
#include <cmath>
#include <vector>

namespace ve::timeline {

// The next stop from t in direction dir (+1 / -1): a keyframe or speed point in
// the kept part, or its start or end. False when there is none left: on to the
// next clip.
inline bool nextStop(const std::vector<float> &marks, float t, float start, float end, int dir, float &stop) {
  const float eps = 2e-3f;
  bool found = false;
  auto offer = [&](float at) {
    if ((at - t) * float(dir) <= eps) return;
    if (!found || (at - stop) * float(dir) < 0.f) stop = at;
    found = true;
  };
  offer(start);
  offer(end);
  for (float m : marks)
    if (m > start && m < end) offer(m);
  return found;
}

// The stretch of the clip the timeline shows.
struct View {
  float from = 0.f, span = 0.f; // span 0: all of it
  float length(float dur) const { return span > 0.f && span < dur ? span : dur; }
  bool zoomed(float dur) const { return length(dur) < dur; }
  void clamp(float dur) {
    if (span <= 0.f || span >= dur) { from = span = 0.f; return; }
    from = fminf(fmaxf(from, 0.f), dur - span);
  }
  // Closer (factor < 1) or farther, with t staying where it is on screen.
  void zoom(float dur, float t, float factor) {
    const float was = length(dur), now = fminf(dur, fmaxf(fminf(0.5f, dur), was * factor));
    from = t - (t - from) * now / was;
    span = now;
    clamp(dur);
  }
  // Brings t back in view: just inside while it is dragged, else by a page.
  void follow(float dur, float t, bool dragged) {
    if (!zoomed(dur)) return;
    const float lead = dragged ? 0.f : span * 0.1f;
    if (t < from) from = dragged ? t : t - span + lead;
    else if (t > from + span) from = dragged ? t - span : t - lead;
    clamp(dur);
  }
};

// The track on screen.
struct Track {
  float x = 0, y = 0, w = 1, h = 1;
  float from = 0, span = 1; // clip seconds
  float px(float t) const { return x + w * (t - from) / span; }
  float time(float at) const { return from + span * (at - x) / w; }
  bool shows(float t) const { return t >= from - 1e-3f && t <= from + span + 1e-3f; }
};

// The nearest of `to` within `reach` pixels of t, else t itself.
inline float snap(const Track &k, float t, const std::vector<float> &to, float reach = 8.f) {
  float best = reach, at = t;
  for (float s : to) {
    float d = fabsf(k.px(s) - k.px(t));
    if (d < best) { best = d; at = s; }
  }
  return at;
}

enum class Part { None, Playhead, Start, End, Key, Speed };

const float kRuler = 14.f; // the strip above the track: always the playhead's, as its head is up there

// A press at x, y on the track.
inline Part partAt(const std::vector<float> &keys, const std::vector<float> &speeds, float start, float end, const Track &k,
                   float x, float y, int &item) {
  item = -1;
  if (x < k.x - 16.f || x >= k.x + k.w + 16.f || y < k.y - kRuler || y >= k.y + k.h + 10.f) return Part::None;
  if (y < k.y) return Part::Playhead;
  const float in = k.px(start), out = k.px(end);
  if (k.shows(start) && x >= in - 14.f && x <= in + 1.f) return Part::Start; // the handles sit outside the kept part
  if (k.shows(end) && x <= out + 14.f && x >= out - 1.f) return Part::End;
  auto nearest = [&](const std::vector<float> &at) {
    float best = 9.f;
    for (size_t i = 0; i < at.size(); ++i) {
      float d = fabsf(k.px(at[i]) - x);
      if (k.shows(at[i]) && d < best) { best = d; item = int(i); }
    }
    return item >= 0;
  };
  const float mid = y - k.y - k.h * 0.5f;
  if (fabsf(mid) <= 11.f) return nearest(keys) ? Part::Key : Part::Playhead;
  if (mid > 11.f && nearest(speeds)) return Part::Speed; // along the bottom
  return Part::Playhead;
}

} // namespace ve::timeline
