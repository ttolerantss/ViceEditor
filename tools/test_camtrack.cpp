// The camera's keyframes against a recorded car: another mode keeps the view, and a target
// recorded for only a part of the clip never sends the camera off. Run by tools/test.sh.
#include "camtrack.h"
#include "replay.h"

#include <cmath>
#include <cstdio>

using namespace ve;
static int g_bad = 0;
#define CHECK(x) do { const bool ok_ = (x); printf("%s  %s\n", ok_ ? "ok  " : "FAIL", #x); g_bad += !ok_; } while (0)

// The stage, without a game: these come before the mod's own when linked.
static Clip g_clip;
static std::vector<replay::Target> g_targets{{0, EntityKind::Player, "Player"}, {1, EntityKind::Vehicle, "Vehicle 1"}};
namespace ve::replay {
const Clip *clip() { return &g_clip; }
const std::vector<Target> &targets() { return g_targets; }
Entity actorOf(uint32_t) { return Entity{}; }
bool followPose(uint32_t id, float t, Vector3 &pos, float &heading) {
  const size_t i = g_clip.frameAt(t);
  for (size_t f = i; f < g_clip.frames.size() && f <= i + 1; ++f) // either of the two around t, as the mod's own
    for (const Sample &s : g_clip.frames[f].samples)
      if (s.entity == id) {
        pos = Vector3{s.pos[0], s.pos[1], s.pos[2]};
        heading = s.rot[2];
        return true;
      }
  return false;
}
} // namespace ve::replay

static float off(const camtrack::Pose &a, const camtrack::Pose &b) {
  return fabsf(a.pos.x - b.pos.x) + fabsf(a.pos.y - b.pos.y) + fabsf(a.pos.z - b.pos.z);
}
static float turned(const camtrack::Pose &a, const camtrack::Pose &b) {
  return fabsf(a.pitch - b.pitch) + fabsf(remainderf(a.yaw - b.yaw, 360.f)) + fabsf(remainderf(a.s.roll - b.s.roll, 360.f));
}

int main() {
  for (int i = 0; i < 100; ++i) { // a car driving and turning, there from 2 s to 6 s of 10
    ClipFrame f;
    f.t = float(i) * 0.1f;
    Sample p;
    p.entity = 0;
    p.pos[0] = -655.f, p.pos[1] = 504.f, p.pos[2] = 2.6f;
    f.samples.push_back(p);
    if (i >= 20 && i <= 60) {
      Sample c;
      c.entity = 1;
      c.pos[0] = -640.f + float(i), c.pos[1] = 520.f, c.pos[2] = 3.3f;
      c.rot[2] = float(i) * 2.f;
      f.samples.push_back(c);
    }
    g_clip.frames.push_back(f);
  }
  float at = 0;
  CHECK(g_clip.nearestTime(1, 4.f, at) && at == 4.f);
  CHECK(g_clip.nearestTime(1, 0.f, at) && fabsf(at - 2.f) < 0.01f);
  CHECK(g_clip.nearestTime(1, 9.f, at) && fabsf(at - 6.f) < 0.01f);
  CHECK(!g_clip.nearestTime(7, 4.f, at));

  Keyframe k; // as in the project that showed it
  k.t = 3.f;
  k.target = 1;
  k.pos[0] = -661.f, k.pos[1] = 500.f, k.pos[2] = 3.9f;
  k.rot[0] = -11.f, k.rot[2] = -57.f;
  k.s.roll = 5.f;
  k.transition = Transition::Linear;
  camtrack::Pose was, now;
  camtrack::resolveKey(k, k.t, was);
  const CamMode all[] = {CamMode::Free, CamMode::LookAt, CamMode::Follow, CamMode::Mounted};
  bool stays = true, kept = true;
  for (CamMode a : all)
    for (CamMode b : all) {
      const Keyframe ka = camtrack::inMode(k, was, a, k.t);
      camtrack::Pose pa;
      camtrack::resolveKey(ka, k.t, pa);
      const Keyframe kb = camtrack::inMode(ka, pa, b, k.t);
      camtrack::resolveKey(kb, k.t, now);
      stays = stays && kb.mode == b && off(was, now) < 0.01f && turned(was, now) < 0.05f;
      kept = kept && kb.t == k.t && kb.target == 1 && kb.transition == Transition::Linear;
    }
  CHECK(stays);
  CHECK(kept);
  // Chase goes straight behind, as far off as it was.
  camtrack::resolveKey(camtrack::inMode(k, was, CamMode::Chase, k.t), k.t, now);
  const float dx = was.pos.x + 610.f, dy = was.pos.y - 520.f, ex = now.pos.x + 610.f, ey = now.pos.y - 520.f;
  CHECK(fabsf(sqrtf(dx * dx + dy * dy) - sqrtf(ex * ex + ey * ey)) < 0.01f && fabsf(now.pos.z - was.pos.z) < 0.01f);

  // Played from end to end, also where the car wasn't recorded.
  bool near = true;
  for (CamMode m : {CamMode::Follow, CamMode::Chase, CamMode::Mounted}) {
    ProjectClip pc;
    pc.keys.push_back(camtrack::inMode(k, was, m, k.t));
    for (float t = 0.f; t < 10.f; t += 0.05f) {
      camtrack::Pose p;
      near = near && camtrack::evaluate(pc, t, p) && fabsf(p.pos.x + 610.f) < 120.f && fabsf(p.pos.y - 520.f) < 80.f;
    }
  }
  CHECK(near);
  printf(g_bad ? "%d FAILED\n" : "PASS\n", g_bad);
  return g_bad != 0;
}
