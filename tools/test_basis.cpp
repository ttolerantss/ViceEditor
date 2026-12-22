// Offline check of src/ve/basis.h (no game needed). Build: cl /EHsc /I..\src\ve test_basis.cpp
#include "basis.h"
#include <cstdio>
#include <cstdlib>
using namespace ve::basis;
static float rnd(float a, float b) { return a + (b - a) * float(rand()) / float(RAND_MAX); }
static float diff(const M3 &a, const M3 &b) {
  float d = 0;
  for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) d = fmaxf(d, fabsf(a.m[i][j] - b.m[i][j]));
  return d;
}
int main() {
  float round = 0, steady = 0, axes = 0, oldTilt = 0;
  for (int n = 0; n < 200000; ++n) {
    Angles car0{rnd(-80, 80), rnd(-180, 180), rnd(-180, 180)}, car1{rnd(-80, 80), rnd(-180, 180), rnd(-180, 180)};
    Angles cam{rnd(-85, 85), rnd(-180, 180), rnd(-180, 180)};
    M3 A = fromAngles(car0), B = fromAngles(car1);
    Angles local = toLocal(A, cam);
    // capture then resolve on the same pose gives the same camera
    round = fmaxf(round, diff(fromAngles(toWorld(A, local)), fromAngles(cam)));
    // on another pose, the camera seen from the car hasn't moved
    steady = fmaxf(steady, diff(mul(transpose(B), fromAngles(toWorld(B, local))), mul(transpose(A), fromAngles(cam))));
    // axes from forward and up (as axesOf measures them)
    float f[3] = {A.m[0][1] * 100, A.m[1][1] * 100, A.m[2][1] * 100}, u[3] = {A.m[0][2] * 100, A.m[1][2] * 100, A.m[2][2] * 100};
    M3 C; if (!fromForwardUp(f, u, C)) { puts("axes failed"); return 1; }
    axes = fmaxf(axes, diff(A, C));
  }
  // The old way (add pitch and yaw, no roll) on a car rolled 35 degrees, camera at its side.
  M3 level = fromAngles({0, 0, 0}), tilt = fromAngles({0, 35, 0});
  Angles cam{-10, 0, 60};
  M3 want = mul(transpose(level), fromAngles(cam)), old = mul(transpose(tilt), fromAngles({-10, 0, 60}));
  oldTilt = acosf(fminf(1.f, (want.m[0][2] * old.m[0][2] + want.m[1][2] * old.m[1][2] + want.m[2][2] * old.m[2][2]))) / kD2R;
  printf("round trip %.6f  steady on car %.6f  axes %.6f (max matrix error)  old method off by %.1f deg\n", round, steady, axes, oldTilt);
  return round < 2e-3f && steady < 2e-3f && axes < 1e-4f ? 0 : 1;
}
