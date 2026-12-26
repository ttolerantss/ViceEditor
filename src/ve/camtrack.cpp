// ViceEditor - the camera and lights of a clip at a given time (see camtrack.h).
#include "camtrack.h"
#include "basis.h"
#include "lightpass.h"
#include "nat.h"
#include "paths.h"
#include "replay.h"

#include <windows.h>

#include <algorithm>
#include <cmath>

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
  return replay::followPose(uint32_t(id), t, pos, heading);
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
  case Transition::Smooth:
  case Transition::Spline:
  default: return u * u * (3.f - 2.f * u);
  }
}

Vector3 catmull(const Vector3 &p0, const Vector3 &p1, const Vector3 &p2, const Vector3 &p3, float u) {
  float u2 = u * u, u3 = u2 * u;
  auto f = [&](float a, float b, float c, float d) {
    return 0.5f * (2 * b + (-a + c) * u + (2 * a - 5 * b + 4 * c - d) * u2 + (-a + 3 * b - 3 * c + d) * u3);
  };
  return game::vec(f(p0.x, p1.x, p2.x, p3.x), f(p0.y, p1.y, p2.y, p3.y), f(p0.z, p1.z, p2.z, p3.z));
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
  float span = b.t - a.t;
  float u = span > 1e-4f ? (t - a.t) / span : 1.f;
  float e = ease(a.transition, u);
  if (sameMount(a, b)) {
    Keyframe m = a;
    const Keyframe &p0 = i > 0 && sameMount(k[i - 1], a) ? k[i - 1] : a;
    const Keyframe &p3 = i + 2 < k.size() && sameMount(b, k[i + 2]) ? k[i + 2] : b;
    auto at = [](const Keyframe &q) { return game::vec(q.pos[0], q.pos[1], q.pos[2]); };
    Vector3 p = a.transition == Transition::Spline
                    ? catmull(at(p0), at(a), at(b), at(p3), e)
                    : game::vec(a.pos[0] + (b.pos[0] - a.pos[0]) * e, a.pos[1] + (b.pos[1] - a.pos[1]) * e,
                                a.pos[2] + (b.pos[2] - a.pos[2]) * e);
    m.pos[0] = p.x; m.pos[1] = p.y; m.pos[2] = p.z;
    m.rot[0] = a.rot[0] + (b.rot[0] - a.rot[0]) * e;
    m.rot[2] = a.rot[2] + wrap(b.rot[2] - a.rot[2]) * e;
    float ra = a.rot[1] + a.s.roll, rb = b.rot[1] + b.s.roll;
    m.s = lerpSettings(a.s, b.s, e);
    m.rot[1] = ra + wrap(rb - ra) * e - m.s.roll;
    World w = resolve(m, t);
    out.pos = w.pos;
    out.pitch = w.pitch;
    out.yaw = w.yaw;
    out.s = m.s;
    out.s.roll = w.roll;
    return true;
  }
  World wa = resolve(a, t), wb = resolve(b, t);
  if (a.transition == Transition::Spline) {
    World w0 = i > 0 ? resolve(k[i - 1], t) : wa;
    World w3 = i + 2 < k.size() ? resolve(k[i + 2], t) : wb;
    out.pos = catmull(w0.pos, wa.pos, wb.pos, w3.pos, e);
  } else {
    out.pos = game::vec(wa.pos.x + (wb.pos.x - wa.pos.x) * e, wa.pos.y + (wb.pos.y - wa.pos.y) * e,
                        wa.pos.z + (wb.pos.z - wa.pos.z) * e);
  }
  out.pitch = wa.pitch + (wb.pitch - wa.pitch) * e;
  out.yaw = wa.yaw + wrap(wb.yaw - wa.yaw) * e;
  out.s = lerpSettings(a.s, b.s, e);
  if (a.mode == CamMode::Mounted || b.mode == CamMode::Mounted) out.s.roll = wa.roll + wrap(wb.roll - wa.roll) * e;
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

namespace {
// The game lights standing in for the clip's lights, one per Light.
std::vector<int> g_ids;
std::vector<int> g_presetSet; // the preset each was last given (-1 none)
std::vector<unsigned> g_ownSet; // and which of its values were replaced since (Light::overrides)
const ProjectClip *g_litClip = nullptr;
bool g_lightsOn = false;
bool gameLights() {
  static const bool on = paths::iniInt("EditorLights", 1) == 1 && paths::iniInt("GameLights", 1) == 1;
  return on;
}
Vector3 dirFrom(float pitchDeg, float yawDeg) {
  float p = pitchDeg * game::kDeg2Rad, y = yawDeg * game::kDeg2Rad;
  return game::vec(-sinf(y) * cosf(p), cosf(y) * cosf(p), sinf(p));
}
} // namespace

// Activation is asynchronous: the preset table is null until _IS_CUSTOM_LIGHTS_ACTIVE turns true.
// Reading a preset before then (or with an index past the count) was the add-light crash.
// See docs/camera-replay/photo-studio-lights.md section 6.
namespace {
Entity g_litPed{};
bool g_pedLit = false;
// Brought up one step at a time, half a second apart, each in the log: a crash
// then shows which step it followed.
constexpr unsigned long long kStepMs = 500;
int g_lightStep = 0; // 1 asked for, 2 ready, 3 the player is lit, 4 in use
unsigned long long g_stepAt = 0;
void lightStep(int step) {
  g_lightStep = step;
  g_stepAt = GetTickCount64();
}
bool lightsUsable() {
  if (!g_lightsOn) {
    if (!lightpass::ready()) return false;
    lightpass::ours(true);
    game::log("lights: activating the game light system");
    nat::activateLights();
    g_lightsOn = true;
    lightStep(1);
  }
  if (!nat::lightsReady()) return false;
  const bool waited = GetTickCount64() - g_stepAt >= kStepMs;
  if (g_lightStep == 1) {
    game::log("lights: ready, %d presets", nat::lightPresetCount());
    lightStep(2);
  } else if (g_lightStep == 2 && waited) {
    game::log("lights: lighting the player");
    g_litPed = game::playerPed();
    nat::enableLightsForPed(g_litPed);
    g_pedLit = true;
    lightStep(3);
  } else if (g_lightStep == 3 && waited) {
    game::log("lights: in use");
    lightStep(4);
  }
  return g_lightStep == 4 && nat::lightPresetCount() > 0;
}
int clampPreset(int p, int n) { return p < 0 ? 0 : (p >= n ? n - 1 : p); }
int g_editing = -2; // light index the Lighting tab has selected, -1 tab closed, -2 not sent yet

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
  if (gameLights() && g_lightsOn && nat::lightsReady() && preset < nat::lightPresetCount()) {
    uint32_t h = nat::lightPresetTitle(preset);
    for (const PresetInfo &p : kPresets)
      if (p.title == h) return &p;
  }
  return &kPresets[preset];
}

int gameLight(size_t i) { return i < g_ids.size() ? g_ids[i] : -1; }

void editingLight(int i) {
  if (!gameLights() || !g_lightsOn || i == g_editing) return;
  g_editing = i;
  nat::lightEditing(i >= 0);
  nat::lightSelected(i >= 0 ? gameLight(size_t(i)) : -1);
}

int lightPresets() {
  if (!gameLights()) return 0;
  if (!g_lightsOn && !lightpass::ready()) return -1;
  return lightsUsable() ? nat::lightPresetCount() : 0;
}

namespace {
bool g_lightsClosing = false;
}

void lightsClosing() {
  if (!g_lightsClosing || g_lightsOn || !nat::lightsReady()) return;
  g_lightsClosing = false;
  nat::deactivateLights();
  lightpass::ours(false);
  game::log("lights: switched off");
}

void clearLights() {
  for (int id : g_ids) nat::removeLight(id);
  g_ids.clear();
  g_presetSet.clear();
  g_ownSet.clear();
  g_litClip = nullptr;
  if (g_lightsOn && g_editing != -2) nat::lightEditing(false);
  g_editing = -2;
  if (g_pedLit) {
    if (nat::exists(g_litPed)) nat::disableLightsForPed(g_litPed);
    g_pedLit = false;
  }
  // Closed while they load: they stay the editor's until they can be switched off
  // (lightsClosing).
  g_lightsClosing = g_lightsOn && !nat::lightsReady();
  if (g_lightsOn && !g_lightsClosing) {
    nat::deactivateLights();
    lightpass::ours(false);
    game::log("lights: switched off");
  }
  g_lightsOn = false;
  g_lightStep = 0;
}

void drawLights(const ProjectClip &c, float t, const Pose &cam) {
  static const bool s_enabled = paths::iniInt("EditorLights", 1) == 1;
  if (!s_enabled) return;
  if (gameLights() && !g_lightsOn && c.lights.empty()) return; // nothing to light yet
  if (gameLights() && !lightsUsable()) return;                 // presets still loading
  const int n = gameLights() ? nat::lightPresetCount() : 0;
  if (&c != g_litClip) { // another clip: every light is set afresh
    g_litClip = &c;
    for (int &p : g_presetSet) p = -1;
  }
  const size_t want = gameLights() ? std::min<size_t>(c.lights.size(), 5) : c.lights.size(); // the game's cap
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
      game::log("lights: added game light %d (preset %d of %d)", id, p, n);
    }
    while (g_ids.size() > want) {
      nat::removeLight(g_ids.back());
      g_ids.pop_back();
      g_presetSet.pop_back();
      g_ownSet.pop_back();
    }
  }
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
    if (!gameLights()) {
      if (placed) nat::light(p, l.rgb[0], l.rgb[1], l.rgb[2], l.range, l.intensity);
      continue;
    }
    int id = g_ids[i];
    const int preset = clampPreset(l.preset, n);
    // The preset copy resets type, colour, shadows, falloff, cone and area. Sent again
    // too when a value of its own is gone (preset colour, or the light before it deleted).
    const unsigned own = l.overrides();
    if (g_presetSet[i] != preset || (g_ownSet[i] & ~own)) {
      nat::lightPreset(id, preset);
      g_presetSet[i] = preset;
      g_ownSet[i] = 0;
    }
    nat::lightVisible(id, placed);
    if (!placed) continue;
    g_ownSet[i] = own;
    Vector3 d = dirFrom(l.aim[0], l.aim[1]);
    if (l.aimAtTarget && haveTarget) {
      float dx = tp.x - p.x, dy = tp.y - p.y, dz = tp.z + 0.6f - p.z;
      float m = sqrtf(dx * dx + dy * dy + dz * dz);
      if (m > 0.01f) d = game::vec(dx / m, dy / m, dz / m);
    }
    // Direction and tangent from one frame, rolled about the aim (Rotation row: roll = v - 90).
    float hx = d.y, hy = -d.x, hn = sqrtf(hx * hx + hy * hy);
    Vector3 right = hn > 0.001f ? game::vec(hx / hn, hy / hn, 0.f) : game::vec(1.f, 0.f, 0.f);
    Vector3 up = game::vec(right.y * d.z - right.z * d.y, right.z * d.x - right.x * d.z, right.x * d.y - right.y * d.x);
    float r = (l.rotation - 90.f) * game::kDeg2Rad, cr = cosf(r), sr = sinf(r);
    Vector3 tan = game::vec(right.x * cr + up.x * sr, right.y * cr + up.y * sr, right.z * cr + up.z * sr);
    nat::lightPos(id, p);
    nat::lightDir(id, d);
    nat::lightTangent(id, tan);
    // The rows' overrides, sent after the preset as the game's setters do.
    if (l.type >= 0 && l.type <= 3) nat::lightType(id, l.type);
    if (l.inner >= 0) nat::spotInner(id, l.inner * game::kDeg2Rad);
    if (l.outer >= 0) nat::spotOuter(id, l.outer * game::kDeg2Rad);
    if (l.areaW >= 0) nat::lightAreaWidthSet(id, l.areaW);
    if (l.areaH >= 0) nat::lightAreaHeightSet(id, l.areaH);
    if (l.rectH >= 0) nat::rectHorizontal(id, l.rectH * game::kDeg2Rad);
    if (l.rectV >= 0) nat::rectVertical(id, l.rectV * game::kDeg2Rad);
    if (l.customColour) nat::lightColour(id, game::vec(l.rgb[0] / 255.f, l.rgb[1] / 255.f, l.rgb[2] / 255.f));
    if (l.softness >= 0) nat::lightFalloff(id, std::min(l.softness, 50.f));
    if (l.shadowMode >= 0) {
      nat::lightMovingShadows(id, l.shadowMode == 1);
      nat::lightShadows(id, l.shadowMode == 2);
    }
    // The game's intensity: easing lerp from 0.001 to the preset's max over the 0..100 slider,
    // times the area for area-scaled presets (the Reflector).
    float slider = std::clamp(float(l.level) / 100.f, 0.f, 1.f);
    float I = nat::easingLerp(nat::lightPresetCurve(preset), slider, 0.001f, nat::lightPresetMax(preset));
    if (nat::lightPresetAreaScaled(preset)) I *= nat::lightAreaHeight(id) * nat::lightAreaWidth(id);
    nat::lightIntensity(id, I);
  }
}

float distanceTo(int target, float t, const Vector3 &from) {
  Vector3 tp;
  float th;
  if (!targetFrame(target, t, tp, th)) return 10.f;
  float dx = tp.x - from.x, dy = tp.y - from.y, dz = tp.z + 0.6f - from.z;
  return sqrtf(dx * dx + dy * dy + dz * dz);
}

} // namespace ve::camtrack
