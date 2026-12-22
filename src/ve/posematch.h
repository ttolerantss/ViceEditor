// ViceEditor - which part of a recorded pose belongs to which part of a skeleton.
//
// A dressed ped's skeleton is several groups of bones one after another: body,
// face, then one per garment, hairstyle and so on. Which there are, and in what
// order, depends on what loaded when, so the same person can have them in
// another order on playback. Written by position, a coat then got the hair's
// bones: pieces flew off heads and clothes went missing.
//
// New clips carry each group's key (a hash of its bones' rest pose). Clips
// from before have only the bones: there each live group is looked for where
// its rest positions fit the recorded ones.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>
#include "clip.h"

namespace ve::posematch {

struct Rest { float t[3]; }; // a live bone's rest position

// By key, then the group in the same place when it has the same size. Returns
// per live group the first recorded bone, or -1 (left to the game).
inline std::vector<int> byKey(const std::vector<PoseGroup> &live, const std::vector<PoseGroup> &rec) {
  std::vector<int> out(live.size(), -1), start(rec.size(), 0);
  std::vector<bool> used(rec.size(), false);
  for (size_t j = 1; j < rec.size(); ++j) start[j] = start[j - 1] + int(rec[j - 1].bones);
  for (size_t i = 0; i < live.size(); ++i)
    for (size_t j = 0; j < rec.size(); ++j)
      if (!used[j] && rec[j].key == live[i].key && rec[j].bones == live[i].bones) {
        out[i] = start[j];
        used[j] = true;
        break;
      }
  if (!live.empty() && !rec.empty() && out[0] < 0 && live[0].bones == rec[0].bones && !used[0]) out[0] = start[0]; // the body
  return out;
}

// By rest position: the share of a group's bones that are not where they rest.
inline std::vector<int> byRest(const std::vector<PoseGroup> &live, const std::vector<Rest> &rest, const std::vector<PoseBone> &rec) {
  const int total = int(rec.size());
  std::vector<int> out(live.size(), -1), first(live.size(), 0), order;
  for (size_t i = 0; i < live.size(); ++i) {
    if (i) first[i] = first[i - 1] + int(live[i - 1].bones);
    order.push_back(int(i));
  }
  std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return live[size_t(a)].bones > live[size_t(b)].bones; });
  std::vector<bool> taken(size_t(total), false);
  auto score = [&](int g, int at, int &known) { // 0 = all fit; stops early once hopeless
    const int n = int(live[size_t(g)].bones);
    int bad = 0;
    known = 0;
    for (int k = 0; k < n; ++k) {
      const PoseBone &b = rec[size_t(at + k)];
      if (std::isnan(b.t[0])) continue; // recorded as "at rest": fits anywhere
      ++known;
      const Rest &r = rest[size_t(first[size_t(g)] + k)];
      float d = fabsf(b.t[0] - r.t[0]) + fabsf(b.t[1] - r.t[1]) + fabsf(b.t[2] - r.t[2]);
      if (!(d < 0.03f) && ++bad * 2 > n) return 1.f;
    }
    return known ? float(bad) / float(known) : 0.f;
  };
  for (int g : order) {
    const int n = int(live[size_t(g)].bones);
    if (n < 1 || n > total) continue;
    float best = 1.f;
    int where = -1;
    for (int at = 0; at + n <= total; ++at) {
      bool free = true;
      for (int k = 0; k < n && free; ++k) free = !taken[size_t(at + k)];
      if (!free) continue;
      int known = 0;
      float s = score(g, at, known);
      const bool same = at == first[size_t(g)];
      if (!same && (n < 4 || known < 3 || known * 10 < n)) continue; // too little to go by: only where it is now
      if (!same) s += 0.02f;
      if (s < best) {
        best = s;
        where = at;
      }
    }
    if (where < 0 || best > 0.4f) continue;
    out[size_t(g)] = where;
    for (int k = 0; k < n; ++k) taken[size_t(where + k)] = true;
  }
  return out;
}

} // namespace ve::posematch
