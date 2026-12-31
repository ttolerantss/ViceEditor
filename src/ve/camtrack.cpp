// ViceEditor - the camera and lights of a clip at a given time (see camtrack.h).
#include "camtrack.h"
#include "camera.h"
#include "basis.h"
#include "lightpass.h"
#include "nat.h"
#include "paths.h"
#include "replay.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ve::camtrack {
namespace {

constexpr float kD2R = game::kDeg2Rad, kR2D = game::kRad2Deg;

// The target's frame at t: position and heading. Target -1 = the player entity.
bool targetFrame(int target, float t, Vector3 &pos, float &heading) {
  int id = target;
  if (id < 0) {
    id = -1;
    for (const auto &tg : replay::targets())
      if (tg.kind == EntityKind::Player) { id = int(tg.id); break; }
    if (id < 0) return false;
  }
  // Recorded for only a part of the clip: from its nearest place, or a camera that
  // goes with it took its few metres' offset for a place in the world.
  const Clip *c = replay::clip();
  return c && c->nearestTime(uint32_t(id), t, t) && replay::followPose(uint32_t(id), t, pos, heading);
}

// Local (x right, y forward, z up) <-> world, by heading only: the camera
// stays level when a car rolls (Mounted uses the full actor matrix instead).
Vector3 localToWorld(const Vector3 &origin, float heading, const float l[3]) {
  float h = heading * kD2R, c = cosf(h), s = sinf(h);
  return game::vec(origin.x + l[0] * c - l[1] * s, origin.y + l[0] * s + l[1] * c, origin.z + l[2]);
}
void worldToLocal(const Vector3 &origin, float heading, const Vector3 &w, float l[3]) {
  float h = heading * kD2R, c = cosf(h), s = sinf(h);
  float dx = w.x - origin.x, dy = w.y - origin.y;
  l[0] = dx * c + dy * s;
  l[1] = -dx * s + dy * c;
  l[2] = w.z - origin.z;
}

void aim(const Vector3 &from, const Vector3 &to, float &pitch, float &yaw) {
  float dx = to.x - from.x, dy = to.y - from.y, dz = to.z - from.z;
  yaw = atan2f(-dx, dy) * kR2D; // game yaw: 0 = +Y, positive = left
  pitch = atan2f(dz, sqrtf(dx * dx + dy * dy)) * kR2D;
}

float wrap(float a) { return fmodf(a + 540.f, 360.f) - 180.f; }

// An entity's axes, measured with the game's own offset native: no guessing at
// how it orders or signs an entity's angles.
bool axesOf(const Entity &e, basis::M3 &out) {
  constexpr float kArm = 100.f; // long, so world coordinates' rounding doesn't show
  Vector3 o = game::localToWorld(e, game::vec(0, 0, 0)), f = game::localToWorld(e, game::vec(0, kArm, 0)),
          u = game::localToWorld(e, game::vec(0, 0, kArm));
  float F[3] = {f.x - o.x, f.y - o.y, f.z - o.z}, U[3] = {u.x - o.x, u.y - o.y, u.z - o.z};
  return basis::fromForwardUp(F, U, out);
}

// One key resolved to world space at time t.
struct World {
  Vector3 pos;
  float pitch, yaw, roll;
};
World resolve(const Keyframe &k, float t) {
  World w{game::vec(k.pos[0], k.pos[1], k.pos[2]), k.rot[0], k.rot[2], k.s.roll};
  Vector3 tp;
  float th = 0;
  if (k.mode == CamMode::Free || !targetFrame(k.target, t, tp, th)) return w;
  Vector3 aimAt = game::vec(tp.x, tp.y, tp.z + 0.6f); // chest height
  switch (k.mode) {
  case CamMode::LookAt:
    aim(w.pos, aimAt, w.pitch, w.yaw);
    w.pitch += k.rot[0]; // keyed pitch/yaw act as framing offsets
    w.yaw += k.rot[2];
    break;
  case CamMode::Follow:
    w.pos = localToWorld(tp, th, k.pos);
    w.yaw = th + k.rot[2];
    break;
  case CamMode::Chase: {
    // pos[0] = distance behind, pos[2] = height; aimed at the target.
    float l[3] = {0, -fabsf(k.pos[0] > 0.1f ? k.pos[0] : 6.f), k.pos[2]};
    w.pos = localToWorld(tp, th, l);
    aim(w.pos, aimAt, w.pitch, w.yaw);
    w.pitch += k.rot[0];
    break;
  }
  case CamMode::Mounted: {
    Entity actor = replay::actorOf(uint32_t(k.target < 0 ? 0 : k.target));
    basis::M3 axes;
    if (nat::exists(actor) && axesOf(actor, axes)) {
      // Bolted on: the whole rotation rides with the target, roll included.
      w.pos = game::localToWorld(actor, game::vec(k.pos[0], k.pos[1], k.pos[2]));
      basis::Angles a = basis::toWorld(axes, {k.rot[0], k.rot[1] + k.s.roll, k.rot[2]});
      w.pitch = a.pitch;
      w.yaw = a.yaw;
      w.roll = a.roll;
    } else {
      w.pos = localToWorld(tp, th, k.pos);
      w.yaw = th + k.rot[2];
    }
    break;
  }
  default:
    break;
  }
  return w;
}

float ease(Transition tr, float u) {
  switch (tr) {
  case Transition::Cut: return 0.f;
  case Transition::Linear: return u;
  case Transition::EaseIn: return u * u;
  case Transition::EaseOut: return 1.f - (1.f - u) * (1.f - u);
  default: return u * u * (3.f - 2.f * u); // Smooth and Spline have their own, glide()
  }
}

bool gliding(Transition t) { return t == Transition::Smooth || t == Transition::Spline; }

// Does the camera pass key i without stopping? Every Smooth move used to slow to
// a standstill at both its ends, so a row of them stopped at each keyframe.
bool passes(const std::vector<Keyframe> &k, size_t i) {
  return i > 0 && i + 1 < k.size() && gliding(k[i - 1].transition) && gliding(k[i].transition) &&
         k[i].t - k[i - 1].t > 1e-3f && k[i + 1].t - k[i].t > 1e-3f;
}

struct P3 { float v[3]; };
P3 of(const Vector3 &p) { return {{p.x, p.y, p.z}}; }

// The speed and direction a point goes through `b` with, between a and c. Taken
// as one: axis by axis, a corner would stop it. Never much faster than the slower
// side, so it doesn't swing out past the keys; a hold on either side is a stop.
P3 through(const P3 &a, const P3 &b, const P3 &c, float h0, float h1, bool wide) {
  P3 m{};
  float l0 = 0, l1 = 0, l = 0;
  for (int i = 0; i < 3; ++i) {
    const float d0 = (b.v[i] - a.v[i]) / h0, d1 = (c.v[i] - b.v[i]) / h1;
    m.v[i] = (d0 * h1 + d1 * h0) / (h0 + h1);
    l0 += d0 * d0;
    l1 += d1 * d1;
    l += m.v[i] * m.v[i];
  }
  const float most = (wide ? 3.f : 1.5f) * sqrtf(fminf(l0, l1)), len = sqrtf(l);
  if (len > most)
    for (float &v : m.v) v *= most / len;
  return m;
}

// From b to c at u 0..1; a and d are the keys beside them, null where it stops.
P3 glide(const P3 *a, const P3 &b, const P3 &c, const P3 *d, const float h[3], float u, bool wideIn, bool wideOut) {
  const P3 in = a ? through(*a, b, c, h[0], h[1], wideIn) : P3{}, out = d ? through(b, c, *d, h[1], h[2], wideOut) : P3{};
  P3 r;
  for (int i = 0; i < 3; ++i) r.v[i] = hermite(b.v[i], c.v[i], in.v[i], out.v[i], h[1], u);
  return r;
}

// Two mounted keys on one target: the move between them happens on the target,
// so blend there and place the result once.
bool sameMount(const Keyframe &a, const Keyframe &b) {
  return a.mode == CamMode::Mounted && b.mode == CamMode::Mounted && a.target == b.target;
}

} // namespace

bool evaluate(const ProjectClip &c, float t, Pose &out) {
  const auto &k = c.keys;
  if (k.empty()) return false;
  size_t i = 0;
  while (i + 1 < k.size() && k[i + 1].t <= t) ++i;
  if (t <= k.front().t || k.size() == 1 || i + 1 >= k.size()) {
    const Keyframe &key = t <= k.front().t ? k.front() : k[i];
    World w = resolve(key, t);
    out.pos = w.pos;
    out.pitch = w.pitch;
    out.yaw = w.yaw;
    out.s = key.s;
    out.s.roll = w.roll;
    return true;
  }
  const Keyframe &a = k[i], &b = k[i + 1];
  const float span = b.t - a.t, u = span > 1e-4f ? (t - a.t) / span : 1.f;
  const bool smooth = gliding(a.transition) && span > 1e-3f;
  const bool from = smooth && passes(k, i), to = smooth && passes(k, i + 1);
  const float h[3] = {from ? a.t - k[i - 1].t : 1.f, span, to ? k[i + 2].t - b.t : 1.f};
  const Keyframe *before = from ? &k[i - 1] : nullptr, *after = to ? &k[i + 2] : nullptr;
  // Both sides of a key must agree on how it is passed: wide only between two Spline moves.
  const bool wideIn = from && a.transition == Transition::Spline && k[i - 1].transition == Transition::Spline;
  const bool wideOut = to && a.transition == Transition::Spline && b.transition == Transition::Spline;
  const float e = smooth ? 0.f : ease(a.transition, u);
  auto blend = [&](const P3 *p0, const P3 &p1, const P3 &p2, const P3 *p3) {
    if (smooth) return glide(p0, p1, p2, p3, h, u, wideIn, wideOut);
    P3 r;
    for (int n = 0; n < 3; ++n) r.v[n] = p1.v[n] + (p2.v[n] - p1.v[n]) * e;
    return r;
  };
  const Settings s = smooth ? glideSettings(before ? &before->s : nullptr, a.s, b.s, after ? &after->s : nullptr, h, u)
                            : lerpSettings(a.s, b.s, e);
  // Angles run on from the key's own, the short way round.
  auto next = [](const P3 &q, const P3 &r) {
    P3 o;
    for (int n = 0; n < 3; ++n) o.v[n] = q.v[n] + wrap(r.v[n] - q.v[n]);
    return o;
  };
  // A neighbor that isn't on the same mount can't be measured against: carry on as this move goes.
  auto onward = [](const P3 &q, const P3 &r, float ratio) {
    P3 o;
    for (int n = 0; n < 3; ++n) o.v[n] = q.v[n] + (q.v[n] - r.v[n]) * ratio;
    return o;
  };
  if (sameMount(a, b)) {
    auto place = [](const Keyframe &q) { return P3{{q.pos[0], q.pos[1], q.pos[2]}}; };
    auto angles = [](const Keyframe &q) { return P3{{q.rot[0], q.rot[1] + q.s.roll, q.rot[2]}}; };
    const P3 p1 = place(a), p2 = place(b), r1 = angles(a), r2 = next(r1, angles(b));
    P3 p0{}, p3{}, r0{}, r3{};
    if (before) {
      const bool on = sameMount(*before, a);
      p0 = on ? place(*before) : onward(p1, p2, h[0] / h[1]);
      r0 = on ? next(r1, angles(*before)) : onward(r1, r2, h[0] / h[1]);
    }
    if (after) {
      const bool on = sameMount(b, *after);
      p3 = on ? place(*after) : onward(p2, p1, h[2] / h[1]);
      r3 = on ? next(r2, angles(*after)) : onward(r2, r1, h[2] / h[1]);
    }
    const P3 p = blend(before ? &p0 : nullptr, p1, p2, after ? &p3 : nullptr);
    const P3 r = blend(before ? &r0 : nullptr, r1, r2, after ? &r3 : nullptr);
    Keyframe m = a;
    m.s = s;
    for (int n = 0; n < 3; ++n) m.pos[n] = p.v[n];
    m.rot[0] = r.v[0];
    m.rot[1] = r.v[1] - s.roll;
    m.rot[2] = r.v[2];
    World w = resolve(m, t);
    out.pos = w.pos;
    out.pitch = w.pitch;
    out.yaw = w.yaw;
    out.s = s;
    out.s.roll = w.roll;
    return true;
  }
  auto angles = [](const World &w) { return P3{{w.pitch, w.roll, w.yaw}}; };
  const World wa = resolve(a, t), wb = resolve(b, t);
  const P3 p1 = of(wa.pos), p2 = of(wb.pos), r1 = angles(wa), r2 = next(r1, angles(wb));
  P3 p0{}, p3{}, r0{}, r3{};
  if (before) {
    const World w = resolve(*before, t);
    p0 = of(w.pos);
    r0 = next(r1, angles(w));
  }
  if (after) {
    const World w = resolve(*after, t);
    p3 = of(w.pos);
    r3 = next(r2, angles(w));
  }
  const P3 p = blend(before ? &p0 : nullptr, p1, p2, after ? &p3 : nullptr);
  const P3 r = blend(before ? &r0 : nullptr, r1, r2, after ? &r3 : nullptr);
  out.pos = game::vec(p.v[0], p.v[1], p.v[2]);
  out.pitch = r.v[0];
  out.yaw = r.v[2];
  out.s = s;
  if (a.mode == CamMode::Mounted || b.mode == CamMode::Mounted) out.s.roll = r.v[1];
  return true;
}

bool resolveKey(const Keyframe &k, float t, Pose &out) {
  World w = resolve(k, t);
  out.pos = w.pos;
  out.pitch = w.pitch;
  out.yaw = w.yaw;
  out.s = k.s;
  out.s.roll = w.roll;
  return true;
}

Keyframe capture(const Vector3 &cam, float pitch, float yaw, const Settings &s, CamMode mode, int target, float t) {
  Keyframe k;
  k.t = t;
  k.mode = mode;
  k.target = target;
  k.s = s;
  k.pos[0] = cam.x; k.pos[1] = cam.y; k.pos[2] = cam.z;
  k.rot[0] = pitch; k.rot[2] = yaw;
  Vector3 tp;
  float th = 0;
  if (mode == CamMode::Free || !targetFrame(target, t, tp, th)) {
    k.mode = CamMode::Free;
    return k;
  }
  Vector3 aimAt = game::vec(tp.x, tp.y, tp.z + 0.6f);
  float ap = 0, ay = 0;
  switch (mode) {
  case CamMode::LookAt:
    aim(cam, aimAt, ap, ay);
    k.rot[0] = pitch - ap; // keep the framing the user set
    k.rot[2] = wrap(yaw - ay);
    break;
  case CamMode::Follow:
  case CamMode::Mounted: {
    Entity actor = replay::actorOf(uint32_t(target < 0 ? 0 : target));
    basis::M3 axes;
    if (mode == CamMode::Mounted && nat::exists(actor) && axesOf(actor, axes)) {
      Vector3 l = game::worldToLocal(actor, cam);
      k.pos[0] = l.x; k.pos[1] = l.y; k.pos[2] = l.z;
      basis::Angles a = basis::toLocal(axes, {pitch, s.roll, yaw});
      k.rot[0] = a.pitch;
      k.rot[1] = wrap(a.roll - s.roll); // the Roll row (Settings::roll) goes on top of this
      k.rot[2] = a.yaw;
    } else {
      worldToLocal(tp, th, cam, k.pos);
      k.rot[2] = wrap(yaw - th);
    }
    break;
  }
  case CamMode::Chase: {
    float l[3];
    worldToLocal(tp, th, cam, l);
    k.pos[0] = sqrtf(l[0] * l[0] + l[1] * l[1]);
    k.pos[1] = 0;
    k.pos[2] = l[2];
    aim(cam, aimAt, ap, ay);
    k.rot[0] = pitch - ap;
    k.rot[2] = 0;
    break;
  }
  default:
    break;
  }
  return k;
}

Keyframe inMode(const Keyframe &k, const Pose &view, CamMode mode, float t) {
  const Keyframe c = capture(view.pos, view.pitch, view.yaw, view.s, mode, k.target, t);
  Keyframe out = k;
  out.mode = c.mode;
  memcpy(out.pos, c.pos, sizeof(out.pos));
  memcpy(out.rot, c.rot, sizeof(out.rot));
  out.s.roll = c.s.roll;
  return out;
}

namespace {
// The game lights standing in for the clip's lights, one per Light.
std::vector<int> g_ids;
std::vector<int> g_presetSet; // the preset each was last given (-1 none)
std::vector<unsigned> g_ownSet; // and which of its values were replaced since (Light::overrides)
// What each game light was last told. Every setter makes the game lay the lights out in the world
// again on its next frame, so, as Photo Studio does, only what is new is sent.
struct Sent {
  int on = -1;
  float v[22];
  Sent() { forget(); }
  void forget() {
    on = -1;
    for (float &x : v) x = NAN; // equal to nothing
  }
  bool news(int at, float x) {
    if (fabsf(v[at] - x) <= 1e-4f) return false;
    v[at] = x;
    return true;
  }
  bool news(int at, const Vector3 &p) {
    if (fabsf(v[at] - p.x) <= 1e-4f && fabsf(v[at + 1] - p.y) <= 1e-4f && fabsf(v[at + 2] - p.z) <= 1e-4f) return false;
    v[at] = p.x, v[at + 1] = p.y, v[at + 2] = p.z;
    return true;
  }
};
std::vector<Sent> g_sent;
const ProjectClip *g_litClip = nullptr;
std::vector<LightMark> g_marks;
bool g_lightsOn = false;
int g_lampWant = -1, g_lampId = -1; // the light to show the lamp of, and the game light that has it
// The lamp is the game's own, drawn in the world, so it must be off for pictures and exports.
void lamp(int id) {
  if (!lightpass::lampReady()) id = -1;
  if (id == g_lampId) return;
  if ((id >= 0) != (g_lampId >= 0)) {
    static int s_told = 0; // what came of it, the first few times
    static unsigned s_frames = 0;
    if (id >= 0) s_frames = lightpass::lampFrames();
    else if (s_told < 5 && ++s_told) game::log("lights: the game drew the lamp in %u frames", lightpass::lampFrames() - s_frames);
    nat::lightEditing(id >= 0);
    lightpass::lamp(id >= 0);
  }
  nat::lightPicked(id);
  g_lampId = id;
}
// The heading a light's own direction is told from.
float aimBase(const Light &l, float t, const Pose &cam) {
  if (!l.aimRides || l.mode == LightMode::World) return 0.f;
  if (l.mode == LightMode::Camera) return cam.yaw;
  Vector3 tp;
  float th = 0;
  return targetFrame(l.target, t, tp, th) ? th : 0.f;
}
bool gameLights() {
  static const bool on = paths::iniInt("EditorLights", 1) == 1 && paths::iniInt("GameLights", 1) == 1;
  return on;
}
Vector3 dirFrom(float pitchDeg, float yawDeg) {
  float p = pitchDeg * game::kDeg2Rad, y = yawDeg * game::kDeg2Rad;
  return game::vec(-sinf(y) * cosf(p), cosf(y) * cosf(p), sinf(p));
}
} // namespace

// The lights come up over a few frames, and reading a preset before they are there
// crashed the game (docs/camera-replay/photo-studio-lights.md section 6). Photo mode,
// which the game starts along with them, is kept out by lightpass.
namespace {
// Brought up a step at a time, each in the log: a crash then shows which step it followed.
constexpr unsigned long long kSettleMs = 500;
unsigned long long g_readyAt = 0;
bool g_inUse = false;
Entity g_litPed{};
bool lightsUsable() {
  if (g_inUse) return true;
  if (!g_lightsOn) {
    if (!lightpass::ready()) return false;
    game::log("lights: asking for them");
    g_lightsOn = true;
    g_readyAt = 0;
    lightpass::start();
    return false;
  }
  if (!lightpass::live() || nat::lightPresetCount() <= 0) return false;
  if (!g_readyAt) {
    g_readyAt = GetTickCount64();
    game::log("lights: there, %d presets", nat::lightPresetCount());
  }
  if (GetTickCount64() - g_readyAt < kSettleMs) return false;
  g_inUse = true;
  game::log("lights: in use");
  // As Photo Studio does on the way in: light the player's own character too.
  game::log("lights: for the player's character");
  g_litPed = game::playerPed();
  nat::enableLightsForPed(g_litPed);
  return true;
}
int clampPreset(int p, int n) { return p < 0 ? 0 : (p >= n ? n - 1 : p); }

// From docs/camera-replay/photo-studio-lights.md section 4.
const PresetInfo kPresets[] = {
    {0xE86B776B, "Stage Light", 1, 20.f, 60.f, 0.1f, 0.f, 8.f},
    {0x8B228D7F, "Reflector", 3, 20.f, 60.f, 0.75f, 0.75f, 8.f},
    {0x88C6A4A7, "Camera Flash", 1, 10.f, 80.f, 0.05f, 0.f, 12.f},
    {0xE3A00975, "Ring Light", 1, 10.f, 80.f, 0.3f, 0.f, 12.f},
    {0x05FCF8DE, "Softbox", 3, 20.f, 60.f, 0.75f, 0.75f, 12.f},
    {0x1FA6C67D, "Bulb", 0, 20.f, 60.f, 0.02f, 0.f, 12.f},
};
} // namespace

const PresetInfo *presetInfo(int preset) {
  if (preset < 0 || preset >= 6) return nullptr;
  // The live title hash picks the entry when the game is ready (in case the order differs).
  if (gameLights() && g_inUse && preset < nat::lightPresetCount()) {
    uint32_t h = nat::lightPresetTitle(preset);
    for (const PresetInfo &p : kPresets)
      if (p.title == h) return &p;
  }
  return &kPresets[preset];
}

int gameLight(size_t i) { return i < g_ids.size() ? g_ids[i] : -1; }

int lightPresets() {
  if (!gameLights()) return 0;
  if (!g_lightsOn && !lightpass::ready()) return -1;
  return lightsUsable() ? nat::lightPresetCount() : 0;
}

void clearLights() {
  // Only the lights go; the game keeps their presets, as nothing else was changed.
  lamp(-1);
  for (int id : g_ids) nat::removeLight(id);
  if (g_inUse && nat::exists(g_litPed)) nat::disableLightsForPed(g_litPed);
  g_marks.clear();
  g_ids.clear();
  g_presetSet.clear();
  g_ownSet.clear();
  g_sent.clear();
  g_litClip = nullptr;
  if (g_lightsOn) game::log("lights: done with");
  lightpass::stop();
  g_lightsOn = g_inUse = false;
}

void drawLights(const ProjectClip &c, float t, const Pose &cam) {
  static const bool s_enabled = paths::iniInt("EditorLights", 1) == 1;
  g_marks.clear();
  if (!s_enabled) return;
  if (gameLights() && !g_lightsOn && c.lights.empty()) return; // nothing to light yet
  if (gameLights() && !lightsUsable()) return;                 // presets still loading
  const int n = gameLights() ? nat::lightPresetCount() : 0;
  if (&c != g_litClip) { // another clip: every light is set afresh
    g_litClip = &c;
    for (int &p : g_presetSet) p = -1;
    for (Sent &x : g_sent) x.forget();
  }
  const size_t want = gameLights() ? std::min<size_t>(c.lights.size(), 5) : c.lights.size(); // the game's cap
  static int s_tellIn = 0; // ticks until the log says how a new light ended up
  static ULONGLONG s_tellAt = 0; // and every so often while there are any
  if (gameLights() && !s_tellIn && !g_ids.empty() && GetTickCount64() >= s_tellAt) s_tellIn = 1;
  const bool tell = s_tellIn && --s_tellIn == 0;
  if (tell) s_tellAt = GetTickCount64() + 20000;
  if (tell) game::log("lights: %s", lightpass::describe().c_str());
  if (gameLights()) {
    while (g_ids.size() < want) {
      int id = nat::addLight();
      int p = clampPreset(c.lights[g_ids.size()].preset, n);
      nat::lightPreset(id, p);
      nat::lightVisible(id, true);
      nat::lightFalloff(id, 2.5f);
      g_ids.push_back(id);
      g_presetSet.push_back(p);
      g_ownSet.push_back(0);
      g_sent.emplace_back();
      game::log("lights: added game light %d (preset %d of %d)", id, p, n);
      s_tellIn = 30;
    }
    while (g_ids.size() > want) {
      if (g_ids.back() == g_lampId) lamp(-1);
      nat::removeLight(g_ids.back());
      g_ids.pop_back();
      g_presetSet.pop_back();
      g_ownSet.pop_back();
      g_sent.pop_back();
    }
  }
  if (gameLights() && !g_ids.empty() && lightpass::keepHolder(cam.pos)) {
    s_tellIn = 30;
    for (Sent &x : g_sent) x.forget();
  }
  bool anyOn = false;
  for (size_t i = 0; i < want; ++i) {
    const Light &l = c.lights[i];
    Vector3 p = game::vec(l.pos[0], l.pos[1], l.pos[2]);
    Vector3 tp;
    float th = 0;
    bool haveTarget = targetFrame(l.target, t, tp, th);
    bool placed = l.on;
    if (l.mode == LightMode::Attached) {
      if (haveTarget) p = localToWorld(tp, th, l.pos);
      else placed = false;
    } else if (l.mode == LightMode::Camera) {
      p = localToWorld(cam.pos, cam.yaw, l.pos);
    }
    Vector3 d = dirFrom(l.aim[0], l.aim[1] + aimBase(l, t, cam));
    if (l.aimAtTarget && haveTarget) {
      float dx = tp.x - p.x, dy = tp.y - p.y, dz = tp.z - p.z;
      float m = sqrtf(dx * dx + dy * dy + dz * dz);
      if (m > 0.01f) d = game::vec(dx / m, dy / m, dz / m);
    }
    if (l.mode != LightMode::Attached || haveTarget) g_marks.push_back({int(i), p, d, l.on});
    if (!gameLights()) {
      if (placed) nat::light(p, l.rgb[0], l.rgb[1], l.rgb[2], l.range, l.intensity);
      continue;
    }
    int id = g_ids[i];
    Sent &sent = g_sent[i];
    const int preset = clampPreset(l.preset, n);
    // The preset copy resets type, colour, shadows, falloff, cone and area. Sent again
    // too when a value of its own is gone (preset colour, or the light before it deleted).
    const unsigned own = l.overrides();
    if (g_presetSet[i] != preset || (g_ownSet[i] & ~own)) {
      nat::lightPreset(id, preset);
      g_presetSet[i] = preset;
      g_ownSet[i] = 0;
      sent.forget();
    }
    if (sent.on != int(placed)) nat::lightVisible(id, placed), sent.on = placed;
    if (!placed) continue;
    anyOn = true;
    g_ownSet[i] = own;
    // Direction and tangent from one frame, rolled about the aim (Rotation row: roll = v - 90).
    float hx = d.y, hy = -d.x, hn = sqrtf(hx * hx + hy * hy);
    Vector3 right = hn > 0.001f ? game::vec(hx / hn, hy / hn, 0.f) : game::vec(1.f, 0.f, 0.f);
    Vector3 up = game::vec(right.y * d.z - right.z * d.y, right.z * d.x - right.x * d.z, right.x * d.y - right.y * d.x);
    float r = (l.rotation - 90.f) * game::kDeg2Rad, cr = cosf(r), sr = sinf(r);
    Vector3 tan = game::vec(right.x * cr + up.x * sr, right.y * cr + up.y * sr, right.z * cr + up.z * sr);
    if (sent.news(0, p)) nat::lightPos(id, p);
    if (sent.news(3, d)) nat::lightDir(id, d);
    if (sent.news(6, tan)) nat::lightTangent(id, tan);
    // The rows' overrides, sent after the preset as the game's setters do.
    if (l.type >= 0 && l.type <= 3 && sent.news(9, float(l.type))) nat::lightType(id, l.type);
    if (l.inner >= 0 && sent.news(10, l.inner)) nat::spotInner(id, l.inner * game::kDeg2Rad);
    if (l.outer >= 0 && sent.news(11, l.outer)) nat::spotOuter(id, l.outer * game::kDeg2Rad);
    if (l.areaW >= 0 && sent.news(12, l.areaW)) nat::lightAreaWidthSet(id, l.areaW);
    if (l.areaH >= 0 && sent.news(13, l.areaH)) nat::lightAreaHeightSet(id, l.areaH);
    if (l.rectH >= 0 && sent.news(14, l.rectH)) nat::rectHorizontal(id, l.rectH * game::kDeg2Rad);
    if (l.rectV >= 0 && sent.news(15, l.rectV)) nat::rectVertical(id, l.rectV * game::kDeg2Rad);
    if (const Vector3 rgb = game::vec(l.rgb[0] / 255.f, l.rgb[1] / 255.f, l.rgb[2] / 255.f); l.customColour && sent.news(16, rgb)) nat::lightColour(id, rgb);
    if (l.softness >= 0 && sent.news(19, l.softness)) nat::lightFalloff(id, std::min(l.softness, 50.f));
    if (l.shadowMode >= 0 && sent.news(20, float(l.shadowMode))) {
      nat::lightMovingShadows(id, l.shadowMode == 1);
      nat::lightShadows(id, l.shadowMode == 2);
    }
    // The game's intensity: easing lerp from 0.001 to the preset's max over the 0..100 slider,
    // times the area for area-scaled presets (the Reflector).
    float slider = std::clamp(float(l.level) / 100.f, 0.f, 1.f);
    float I = nat::easingLerp(nat::lightPresetCurve(preset), slider, 0.001f, nat::lightPresetMax(preset));
    if (nat::lightPresetAreaScaled(preset)) I *= nat::lightAreaHeight(id) * nat::lightAreaWidth(id);
    if (sent.news(21, I)) nat::lightIntensity(id, I);
    if (tell) {
      const float cx = p.x - cam.pos.x, cy = p.y - cam.pos.y, cz = p.z - cam.pos.z;
      game::log("lights: light %d at %.1f %.1f %.1f, %.1f m from the camera, %.1f m from its target, brightness %.2f, reach %.1f m", id,
                p.x, p.y, p.z, sqrtf(cx * cx + cy * cy + cz * cz), haveTarget ? distanceTo(l.target, t, p) : -1.f, I, nat::lightFalloffGet(id));
    }
  }
  if (gameLights() && !g_ids.empty() && lightpass::mend(!anyOn)) s_tellIn = 30;
  if (gameLights()) lamp(g_lampWant >= 0 && size_t(g_lampWant) < g_ids.size() ? g_ids[size_t(g_lampWant)] : -1);
}

void showLamp(int index) { g_lampWant = index; }
bool lampShown(int index) { return g_lampId >= 0 && gameLight(size_t(index)) == g_lampId; }

void pointLight(Light &l, float pitch, float yaw, float t, const Pose &cam) {
  l.aimAtTarget = false;
  l.aimRides = l.mode != LightMode::World;
  l.aim[0] = pitch;
  l.aim[1] = wrap(yaw - aimBase(l, t, cam));
}

bool flyLight(Light &l, const LightMark &at, const Flight &f, float t, const Pose &cam) {
  const bool moved = f.forward != 0.f || f.right != 0.f || f.up != 0.f, turned = f.yaw != 0.f || f.pitch != 0.f;
  if (moved) { // as Photo Studio does: across the ground the way the camera looks, and straight up and down
    const float y = cam.yaw * game::kDeg2Rad, s = sinf(y), c = cosf(y);
    moveLight(l, game::vec(at.pos.x - s * f.forward + c * f.right, at.pos.y + c * f.forward + s * f.right, at.pos.z + f.up), t, cam);
  }
  if (turned) {
    const float pitch = asinf(std::clamp(at.dir.z, -1.f, 1.f)) / game::kDeg2Rad, yaw = atan2f(-at.dir.x, at.dir.y) / game::kDeg2Rad;
    pointLight(l, std::clamp(pitch + f.pitch, -89.f, 89.f), yaw + f.yaw, t, cam);
  }
  if (f.roll != 0.f) l.rotation = std::clamp(l.rotation + f.roll, 0.f, 180.f);
  return moved || turned || f.roll != 0.f;
}

void setLightMode(Light &l, LightMode mode, const LightMark &at, float t, const Pose &cam) {
  const bool own = !l.aimAtTarget;
  l.mode = mode;
  moveLight(l, at.pos, t, cam);
  if (own) pointLight(l, asinf(std::clamp(at.dir.z, -1.f, 1.f)) / game::kDeg2Rad, atan2f(-at.dir.x, at.dir.y) / game::kDeg2Rad, t, cam);
}

const std::vector<LightMark> &lightMarks() { return g_marks; }

void moveLight(Light &l, const Vector3 &to, float t, const Pose &cam) {
  Vector3 tp;
  float th = 0;
  l.pos[0] = to.x; l.pos[1] = to.y; l.pos[2] = to.z;
  if (l.mode == LightMode::Attached && targetFrame(l.target, t, tp, th)) worldToLocal(tp, th, to, l.pos);
  else if (l.mode == LightMode::Camera) worldToLocal(cam.pos, cam.yaw, to, l.pos);
}

// Photo Studio's Add Light: halfway from the camera to the subject, pointed at it,
// or a meter ahead of the camera when that isn't in the picture, with 2.5 m of reach.
// Its subject is close by. Ours may be a car across the road: a light that wouldn't
// reach it stays within a few meters of it and reaches past it instead.
void placeLight(Light &l, float t, const Pose &cam) {
  constexpr float kReach = 2.5f; // Photo Studio's
  Vector3 tp;
  float th = 0, sx = 0, sy = 0;
  const bool have = targetFrame(l.target, t, tp, th);
  auto from = [&](const Vector3 &p) {
    const float dx = p.x - tp.x, dy = p.y - tp.y, dz = p.z - tp.z;
    return sqrtf(dx * dx + dy * dy + dz * dz);
  };
  if (have) {
    const float away = from(cam.pos), off = std::min(away * 0.5f, 4.f), k = away > 0.01f ? off / away : 0.f;
    const Vector3 at = game::vec(tp.x + (cam.pos.x - tp.x) * k, tp.y + (cam.pos.y - tp.y) * k, tp.z + (cam.pos.z - tp.z) * k);
    if (off > 0.2f && game::worldToScreen(at, &sx, &sy)) {
      l.aimAtTarget = true;
      l.softness = off <= kReach * 0.8f ? kReach : ceilf(off * 2.f * 2.f) * 0.5f;
      moveLight(l, at, t, cam);
      return;
    }
  }
  const Vector3 d = dirFrom(cam.pitch, cam.yaw), at = game::vec(cam.pos.x + d.x, cam.pos.y + d.y, cam.pos.z + d.z);
  l.softness = have && from(at) <= kReach * 0.8f ? kReach : 8.f;
  moveLight(l, at, t, cam);
  pointLight(l, cam.pitch, cam.yaw, t, cam);
}

float distanceTo(int target, float t, const Vector3 &from) {
  Vector3 tp;
  float th;
  if (!targetFrame(target, t, tp, th)) return 10.f;
  float dx = tp.x - from.x, dy = tp.y - from.y, dz = tp.z + 0.6f - from.z;
  return sqrtf(dx * dx + dy * dy + dz * dz);
}

} // namespace ve::camtrack
