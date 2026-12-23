// ViceEditor - a clip's shots: where each bullet goes and whom it meets.
#pragma once
#include "clip.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace ve::shots {

struct Shot {
  float t = 0;
  uint16_t by = 0;
  uint32_t weapon = 0;
  bool known = false; // to: where it landed (recorded), or the person it was aimed at
  float to[3] = {0, 0, 0};
  std::vector<uint16_t> bodies; // people at that spot: they must be solid for it to land
};

// How far a point is from someone, standing (pos is about their middle) or lying.
inline float fromBody(const Sample &s, const float p[3]) {
  const float dx = p[0] - s.pos[0], dy = p[1] - s.pos[1], dz = p[2] - s.pos[2];
  const float up = std::fmax(0.f, std::fabs(dz) - 0.9f);
  return std::sqrt(dx * dx + dy * dy + up * up);
}

inline bool person(const Clip &c, const Sample &s) {
  return s.entity < c.entities.size() && c.entities[s.entity].kind == uint8_t(EntityKind::Ped) &&
         !(s.flags & kSampleInVehicle);
}

inline std::vector<Shot> find(const Clip &c) {
  std::vector<Shot> out;
  std::vector<bool> used(c.events.size(), false);
  for (const ClipEvent &e : c.events) {
    if (e.kind != kEvWeapon || !(e.flags & 1)) continue;
    Shot s;
    s.t = e.t;
    s.by = e.entity;
    s.weapon = evBits(e, 0);
    if (!s.weapon || s.weapon == kUnarmed) continue;
    // Where it landed is seen in the same game frame or a few later.
    for (size_t i = 0; i < c.events.size() && !s.known; ++i) {
      const ClipEvent &h = c.events[i];
      if (used[i] || h.kind != kEvImpact || h.entity != e.entity || h.t < e.t - 1e-4f || h.t > e.t + 0.25f) continue;
      used[i] = s.known = true;
      for (int k = 0; k < 3; ++k) s.to[k] = h.v[k];
    }
    const ClipFrame *f = c.frames.empty() ? nullptr : &c.frames[c.frameAt(e.t)];
    float p[3], r[3], fov;
    if (f && !s.known && e.entity < c.entities.size() && c.entities[e.entity].kind == uint8_t(EntityKind::Player) &&
        c.cameraAt(e.t, p, r, fov)) {
      // Clips without it: the player aimed where the camera looked. Whoever stood
      // on that line was the target, also behind a fence that bullets go through.
      const float rx = r[0] * 0.01745329f, rz = r[2] * 0.01745329f;
      const float d[3] = {-std::sin(rz) * std::cos(rx), std::cos(rz) * std::cos(rx), std::sin(rx)};
      float from = 1.f, best = 1e9f;
      for (const Sample &m : f->samples)
        if (m.entity == e.entity)
          from = (m.pos[0] - p[0]) * d[0] + (m.pos[1] - p[1]) * d[1] + (m.pos[2] - p[2]) * d[2] + 0.6f; // past the shooter
      for (const Sample &m : f->samples) {
        if (!person(c, m) || m.entity == e.entity) continue;
        const float l = (m.pos[0] - p[0]) * d[0] + (m.pos[1] - p[1]) * d[1] + (m.pos[2] - p[2]) * d[2];
        const float at[3] = {p[0] + d[0] * l, p[1] + d[1] * l, p[2] + d[2] * l};
        if (l < from || l > 250.f || l >= best || fromBody(m, at) > 0.45f) continue;
        best = l;
        s.known = true;
        for (int k = 0; k < 3; ++k) s.to[k] = at[k];
      }
    }
    if (f && s.known)
      for (const Sample &m : f->samples)
        if (person(c, m) && m.entity != e.entity && fromBody(m, s.to) < 1.1f) s.bodies.push_back(m.entity);
    out.push_back(std::move(s));
  }
  std::stable_sort(out.begin(), out.end(), [](const Shot &a, const Shot &b) { return a.t < b.t; });
  return out;
}

} // namespace ve::shots
