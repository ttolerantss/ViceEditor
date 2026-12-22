// ViceEditor - a target's axes and the camera's angles in them (Mounted).
//
// Angles are the game's: R = Rz(yaw) * Rx(pitch) * Ry(roll), degrees, the
// camera looks along +Y. Adding a car's angles to a camera's only works while
// the car is level; here the rotations are multiplied, so a mounted camera
// keeps its place on the car through hills, corners, jumps and rolls.
// No game calls, so it can be tested on its own (tools/test_basis.cpp).
#pragma once
#include <cmath>

namespace ve::basis {

struct M3 { float m[3][3]; };                 // columns: right, forward, up
struct Angles { float pitch, roll, yaw; };

constexpr float kD2R = 0.01745329251994f;

inline float wrap180(float a) {
  a = fmodf(a, 360.f);
  return a > 180.f ? a - 360.f : (a < -180.f ? a + 360.f : a);
}

inline M3 fromAngles(const Angles &a) {
  float cp = cosf(a.pitch * kD2R), sp = sinf(a.pitch * kD2R), cr = cosf(a.roll * kD2R), sr = sinf(a.roll * kD2R),
        cy = cosf(a.yaw * kD2R), sy = sinf(a.yaw * kD2R);
  return {{{cy * cr - sy * sp * sr, -sy * cp, cy * sr + sy * sp * cr},
           {sy * cr + cy * sp * sr, cy * cp, sy * sr - cy * sp * cr},
           {-cp * sr, sp, cp * cr}}};
}

inline Angles toAngles(const M3 &r) {
  float flat = sqrtf(r.m[0][1] * r.m[0][1] + r.m[1][1] * r.m[1][1]);
  Angles a;
  a.pitch = atan2f(r.m[2][1], flat) / kD2R; // asin loses precision near +-90
  if (flat < 1e-5f) { // straight up or down: yaw and roll turn about the same axis
    a.roll = 0.f;
    a.yaw = atan2f(r.m[1][0], r.m[0][0]) / kD2R;
  } else {
    a.roll = atan2f(-r.m[2][0], r.m[2][2]) / kD2R;
    a.yaw = atan2f(-r.m[0][1], r.m[1][1]) / kD2R;
  }
  return a;
}

inline M3 mul(const M3 &a, const M3 &b) {
  M3 o{};
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j) o.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j];
  return o;
}
inline M3 transpose(const M3 &a) {
  M3 o{};
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j) o.m[i][j] = a.m[j][i];
  return o;
}

// Axes from two measured directions (forward, up): orthonormal. False if they are no use.
inline bool fromForwardUp(const float f[3], const float u[3], M3 &o) {
  float fl = sqrtf(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
  if (!(fl > 1e-4f)) return false;
  float F[3] = {f[0] / fl, f[1] / fl, f[2] / fl};
  float R[3] = {F[1] * u[2] - F[2] * u[1], F[2] * u[0] - F[0] * u[2], F[0] * u[1] - F[1] * u[0]}; // forward x up
  float rl = sqrtf(R[0] * R[0] + R[1] * R[1] + R[2] * R[2]);
  if (!(rl > 1e-4f)) return false;
  for (float &v : R) v /= rl;
  float U[3] = {R[1] * F[2] - R[2] * F[1], R[2] * F[0] - R[0] * F[2], R[0] * F[1] - R[1] * F[0]};
  for (int i = 0; i < 3; ++i) o.m[i][0] = R[i], o.m[i][1] = F[i], o.m[i][2] = U[i];
  return true;
}

// The camera's angles in the target's frame, and back.
inline Angles toLocal(const M3 &target, const Angles &world) { return toAngles(mul(transpose(target), fromAngles(world))); }
inline Angles toWorld(const M3 &target, const Angles &local) { return toAngles(mul(target, fromAngles(local))); }

} // namespace ve::basis
