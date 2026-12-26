// ViceEditor - people the game was animating in little detail while recording.
//
// Someone far from the player gets about 200 of their 870 bones animated: the
// body, but not the face, the fingers or the bones clothes hang on, which the
// game leaves at rest. It draws them with simple meshes then, so nobody sees.
// On playback the camera may stand right beside them: skin came through their
// clothes, until the moment the game had begun to animate them in full, when
// everything snapped into place (spam.mp4 at 6.8 s, two people at once).
//
// So where a bone is at rest only for lack of detail, it gets what it was the
// last time and the next time the game did animate it. If it never did, the bone
// is marked "live": the stand-in keeps the game's own, which fits the clothes.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <vector>
#include "animals.h"
#include "clip.h"

namespace ve::detail {

constexpr size_t kSkeleton = 300; // fewer bones than this: not a person, left alone
constexpr float kLow = 0.45f;     // more than this share of rotations at rest: little detail

inline bool restQ(const PoseBone &b) { return !b.q[0] && !b.q[1] && !b.q[2] && !b.q[3]; }
inline bool restT(const PoseBone &b) { return std::isnan(b.t[0]); }
inline bool restS(const PoseSize &z) { return z.s[0] == kSizeAtRest; }

struct Tally { int people = 0, frames = 0; size_t filled = 0, live = 0; };

// One group of bones (the body, a garment...) of one person, in each frame that has it.
struct Piece {
  PoseFrame *pose;
  float t;
  size_t first; // where the group starts in the pose
  bool low;
};

// Runs over the frames once: `known` says whether a frame can be gone by, and
// every stretch of frames that can't is filled from the ones around it.
template <class Known, class Mix, class Live>
void bridge(std::vector<Piece> &run, size_t bones, Known known, Mix mix, Live live) {
  std::vector<int> last(bones, -1);
  const int n = int(run.size());
  auto fill = [&](size_t b, int from, int to) { // the frames between two known ones (-1 / n: none)
    for (int f = from + 1; f < to; ++f) {
      if (from < 0 && to >= n) live(run[size_t(f)], b);
      else if (from < 0) mix(run[size_t(f)], run[size_t(to)], run[size_t(to)], 0.f, b);
      else if (to >= n) mix(run[size_t(f)], run[size_t(from)], run[size_t(from)], 0.f, b);
      else {
        const float span = run[size_t(to)].t - run[size_t(from)].t;
        mix(run[size_t(f)], run[size_t(from)], run[size_t(to)], span > 1e-4f ? (run[size_t(f)].t - run[size_t(from)].t) / span : 0.f, b);
      }
    }
  };
  for (int f = 0; f < n; ++f)
    for (size_t b = 0; b < bones; ++b) {
      if (!known(run[size_t(f)], b)) continue;
      if (last[b] < f - 1) fill(b, last[b], f);
      last[b] = f;
    }
  for (size_t b = 0; b < bones; ++b)
    if (last[b] < n - 1) fill(b, last[b], n);
}

inline Tally fill(Clip &c) {
  Tally sum;
  // person -> (group, which one of those alike) -> its frames
  struct Key {
    uint32_t who, key, bones, nth;
    bool operator<(const Key &o) const {
      return who != o.who ? who < o.who : key != o.key ? key < o.key : bones != o.bones ? bones < o.bones : nth < o.nth;
    }
  };
  std::map<Key, std::vector<Piece>> runs;
  std::map<uint32_t, int> lows;
  for (ClipFrame &fr : c.frames)
    for (size_t i = 0; i < fr.samples.size() && i < fr.poses.size(); ++i) {
      PoseFrame &p = fr.poses[i];
      if (p.bones.size() < kSkeleton) continue;
      const uint32_t who = fr.samples[i].entity;
      if (who < c.entities.size() && animals::isAnimal(c.entities[who])) continue; // a chimpanzee has 315 bones
      const PoseLayout *l = c.layoutAt(who, fr.t);
      if (!l) continue; // a clip from before layouts were kept
      size_t total = 0, rest = 0;
      for (const PoseGroup &g : l->groups) total += g.bones;
      if (total != p.bones.size()) continue;
      for (const PoseBone &b : p.bones) rest += restQ(b);
      const bool low = float(rest) > kLow * float(p.bones.size());
      lows[who] += low;
      size_t at = 0;
      for (size_t g = 0; g < l->groups.size(); at += l->groups[g].bones, ++g) {
        uint32_t nth = 0;
        for (size_t h = 0; h < g; ++h) nth += l->groups[h] == l->groups[g];
        runs[{who, l->groups[g].key, l->groups[g].bones, nth}].push_back({&p, fr.t, at, low});
      }
    }
  for (const auto &w : lows) {
    sum.people += w.second > 0;
    sum.frames += w.second;
  }
  for (auto &r : runs) {
    if (!lows[r.first.who]) continue;
    std::vector<Piece> &run = r.second;
    const size_t bones = r.first.bones;
    auto bone = [](const Piece &p, size_t b) -> PoseBone & { return p.pose->bones[p.first + b]; };
    bridge(run, bones, [&](const Piece &p, size_t b) { return !p.low || !restQ(bone(p, b)); },
           [&](Piece &to, const Piece &x, const Piece &y, float k, size_t b) {
             const PoseBone &p = bone(x, b), &q = bone(y, b);
             PoseBone &o = bone(to, b);
             ++sum.filled;
             if (restQ(p) || restQ(q)) { memcpy(o.q, (k < 0.5f ? p : q).q, sizeof(o.q)); return; }
             float a[4], z[4], dot = 0, len = 0;
             for (int i = 0; i < 4; ++i) { a[i] = unpackUnit(p.q[i]); z[i] = unpackUnit(q.q[i]); dot += a[i] * z[i]; }
             for (int i = 0; i < 4; ++i) { a[i] += (z[i] * (dot < 0 ? -1.f : 1.f) - a[i]) * k; len += a[i] * a[i]; }
             len = len > 1e-8f ? 1.f / sqrtf(len) : 0.f;
             for (int i = 0; i < 4; ++i) o.q[i] = packUnit(a[i] * len);
           },
           [&](Piece &p, size_t b) { bone(p, b).q[0] = kLiveQ; ++sum.live; });
    bridge(run, bones, [&](const Piece &p, size_t b) { return !p.low || !restT(bone(p, b)); },
           [&](Piece &to, const Piece &x, const Piece &y, float k, size_t b) {
             const PoseBone &p = bone(x, b), &q = bone(y, b);
             PoseBone &o = bone(to, b);
             if (restT(p) || restT(q)) { memcpy(o.t, (k < 0.5f ? p : q).t, sizeof(o.t)); return; }
             for (int i = 0; i < 3; ++i) o.t[i] = p.t[i] + (q.t[i] - p.t[i]) * k;
           },
           [&](Piece &p, size_t b) { bone(p, b).t[0] = INFINITY; });
    bool sized = true;
    for (const Piece &p : run) sized &= p.pose->sizes.size() == p.pose->bones.size();
    if (!sized) continue;
    auto size = [](const Piece &p, size_t b) -> PoseSize & { return p.pose->sizes[p.first + b]; };
    bridge(run, bones, [&](const Piece &p, size_t b) { return !p.low || !restS(size(p, b)); },
           [&](Piece &to, const Piece &x, const Piece &y, float k, size_t b) {
             const PoseSize p = size(x, b), q = size(y, b);
             if (restS(p) || restS(q)) { size(to, b) = k < 0.5f ? p : q; return; }
             for (int i = 0; i < 3; ++i) size(to, b).s[i] = int16_t(lrintf(float(p.s[i]) + float(q.s[i] - p.s[i]) * k));
           },
           [&](Piece &p, size_t b) { size(p, b).s[0] = kLiveSize; });
  }
  return sum;
}

} // namespace ve::detail
