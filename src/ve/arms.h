// ViceEditor - arms recorded in first person.
//
// In first person the game pulls both upper arms off the shoulders, a good 20 cm,
// so that the hands meet the camera. Nobody sees that in first person, but a clip
// is looked at from outside: there the arms hung beside the body and the sleeves
// were torn open. Here the shoulders go back to where they belong, and each arm is
// bent anew so that its hand stays where it was recorded. What is out of reach
// brings both hands closer together, so a rifle stays in both.
//
// Everything is worked out in the space of the bone both collarbones hang on.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include "clip.h"

namespace ve::arms {

struct V { float x = 0, y = 0, z = 0; };
struct Q { float x = 0, y = 0, z = 0, w = 1; };
inline V operator+(V a, V b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V operator-(V a, V b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V operator*(V a, float k) { return {a.x * k, a.y * k, a.z * k}; }
inline float dot(V a, V b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V cross(V a, V b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float len(V a) { return sqrtf(dot(a, a)); }
inline V unit(V a, V other) { const float l = len(a); return l > 1e-5f ? a * (1.f / l) : other; }
inline Q norm(Q q) {
  const float l = sqrtf(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
  return l > 1e-6f ? Q{q.x / l, q.y / l, q.z / l, q.w / l} : Q{};
}
inline Q operator*(Q a, Q b) {
  return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
          a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
inline Q inv(Q q) { return {-q.x, -q.y, -q.z, q.w}; }
inline V turn(Q q, V v) {
  const V u{q.x, q.y, q.z}, t = cross(u, v) * 2.f;
  return v + t * q.w + cross(u, t);
}
// The shortest turn from one direction (unit) to another.
inline Q between(V a, V b) {
  const float d = dot(a, b);
  if (d < -0.9999f) {
    const V n = unit(cross(a, fabsf(a.x) < 0.8f ? V{1, 0, 0} : V{0, 1, 0}), {0, 0, 1});
    return {n.x, n.y, n.z, 0};
  }
  const V c = cross(a, b);
  return norm({c.x, c.y, c.z, 1.f + d});
}

struct Rest { Q q; V t; };
struct Arm {
  int bone[4] = {-1, -1, -1, -1}; // collarbone, upper arm, forearm, hand
  Rest rest[4];
};
struct Skeleton {
  Arm arm[2];
  bool known = false;
};
inline const char *const kNames[2][4] = {{"SKEL_L_Clavicle", "SKEL_L_UpperArm", "SKEL_L_Forearm", "SKEL_L_Hand"},
                                         {"SKEL_R_Clavicle", "SKEL_R_UpperArm", "SKEL_R_Forearm", "SKEL_R_Hand"}};

// How far out of its shoulder an arm is before anything is done, and from where
// on it is put back whole (m). Ordinary movement stays under the first.
constexpr float kLoose = 0.02f, kOff = 0.05f;

// True when something was put right. gap: the largest one found (m), for the log.
inline bool fix(PoseFrame &pose, const Skeleton &sk, float *gap = nullptr) {
  if (gap) *gap = 0.f;
  if (!sk.known) return false;
  struct Side { Q clav, upper, fore, hand; V s0, e0, h0, s, h, root; float up = 0, low = 0; } w[2];
  float most = 0.f;
  for (int i = 0; i < 2; ++i) {
    const Arm &a = sk.arm[i];
    Q q[4];
    V t[4];
    for (int k = 0; k < 4; ++k) {
      if (a.bone[k] < 0 || size_t(a.bone[k]) >= pose.bones.size()) return false;
      const PoseBone &b = pose.bones[size_t(a.bone[k])];
      if (b.q[0] == kLiveQ || std::isinf(b.t[0])) return false; // left to the game
      const Q r{unpackUnit(b.q[0]), unpackUnit(b.q[1]), unpackUnit(b.q[2]), unpackUnit(b.q[3])};
      q[k] = r.x * r.x + r.y * r.y + r.z * r.z + r.w * r.w > 0.25f ? norm(r) : a.rest[k].q;
      t[k] = std::isnan(b.t[0]) ? a.rest[k].t : V{b.t[0], b.t[1], b.t[2]};
    }
    const V off = t[1] - a.rest[1].t;
    const float d = len(off), u = std::clamp((d - kLoose) / (kOff - kLoose), 0.f, 1.f);
    most = std::max(most, d);
    Side &s = w[i];
    s.clav = q[0];
    s.upper = s.clav * q[1];
    s.fore = s.upper * q[2];
    s.hand = s.fore * q[3];
    s.s0 = t[0] + turn(s.clav, t[1]);
    s.e0 = s.s0 + turn(s.upper, t[2]);
    s.h0 = s.e0 + turn(s.fore, t[3]);
    s.root = a.rest[1].t + off * (1.f - u * u * (3.f - 2.f * u));
    s.s = t[0] + turn(s.clav, s.root);
    s.h = s.h0;
    s.up = len(t[2]);
    s.low = len(t[3]);
  }
  if (gap) *gap = most;
  if (most <= kLoose) return false;
  // Both hands by the same way, so what they hold together stays in both.
  V by{};
  for (int n = 0; n < 24; ++n) {
    bool out = false;
    for (Side &s : w) {
      const V to = s.h0 + by - s.s;
      const float far_ = len(to) - (s.up + s.low) * 0.985f;
      if (far_ <= 1e-4f) continue;
      by = by - unit(to, {1, 0, 0}) * far_;
      out = true;
    }
    if (!out) break;
  }
  for (int i = 0; i < 2; ++i) {
    Side &s = w[i];
    const Arm &a = sk.arm[i];
    const V to = s.h0 + by - s.s, dir = unit(to, {1, 0, 0});
    const float d = std::clamp(len(to), fabsf(s.up - s.low) + 1e-3f, (s.up + s.low) * 0.999f);
    // The elbow, on the side it was.
    const float along = (s.up * s.up - s.low * s.low + d * d) / (2.f * d), high = sqrtf(std::max(0.f, s.up * s.up - along * along));
    V side = s.e0 - s.s0;
    const V was = unit(s.h0 - s.s0, dir);
    side = turn(between(was, dir), side - was * dot(side, was));
    side = unit(side - dir * dot(side, dir), unit(cross(dir, {0, 0, 1}), {0, 1, 0}));
    const V elbow = s.s + dir * along + side * high, hand = s.s + dir * d;
    const Q upper = norm(between(unit(s.e0 - s.s0, dir), unit(elbow - s.s, dir)) * s.upper);
    const Q fore = norm(between(unit(s.h0 - s.e0, dir), unit(hand - elbow, dir)) * s.fore);
    const Q local[4] = {{}, norm(inv(s.clav) * upper), norm(inv(upper) * fore), norm(inv(fore) * s.hand)};
    for (int k = 1; k < 4; ++k) {
      PoseBone &b = pose.bones[size_t(a.bone[k])];
      b.q[0] = packUnit(local[k].x);
      b.q[1] = packUnit(local[k].y);
      b.q[2] = packUnit(local[k].z);
      b.q[3] = packUnit(local[k].w);
    }
    PoseBone &b = pose.bones[size_t(a.bone[1])];
    b.t[0] = s.root.x;
    b.t[1] = s.root.y;
    b.t[2] = s.root.z;
  }
  return true;
}

} // namespace ve::arms
