// ViceEditor - one clip of a project, staged and shown (see session.h).
#include "session.h"
#include "../input.h"
#include "camdrive.h"
#include "camera.h"
#include "detail.h"
#include "effects.h"
#include "nat.h"
#include "paths.h"
#include "playervis.h"
#include "replay.h"
#include "shake.h"
#include "sound.h"

#include <cmath>
#include <memory>
#include <string>
#include <vector>

namespace ve::session {
namespace {

Project *g_project = nullptr;
int g_index = -1;
uint32_t g_id = 0;           // ProjectClip::id of the clip shown
const Clip *g_clip = nullptr; // and its recording
// Every recording the project uses, staged once however often it is used: only
// one clip shows at a time. Those removed from it since stay staged, so undoing
// the removal is instant.
std::vector<std::unique_ptr<Clip>> g_clips;
std::vector<std::string> g_paths;            // what g_clips were loaded from
bool g_open = false;
bool g_camUp = false;
bool g_hadControl = true;

// The game camera as recorded: the default view of a clip with no keyframes,
// until the user flies the camera themselves.
bool g_gameCam = false;
float g_gcSet[7] = {}; // the pose last set from it (x y z pitch yaw roll fov), to notice the user moving
float g_gcT = -1.f;    // and the clip time it was for
bool g_gcHave = false;
// Clock and weather followed through the clip, applied when they change.
int g_lastMinute = -1;
uint32_t g_lastWeather = 0;
bool g_input = true;     // the free camera takes keys, mouse and sticks
bool g_haveLive = false; // a live follow camera is anchored (see show)

void resetFollowers() {
  const Clip &c = *g_clip;
  float pos[3], rot[3], fov;
  g_gameCam = c.cameraAt(0, pos, rot, fov) && g_project && g_project->clips[size_t(g_index)].keys.empty();
  g_gcHave = false;
  g_haveLive = false; // anchor afresh: the last clip's offset and target aren't this one's
  g_lastMinute = -1;
  g_lastWeather = 0;
}

// Clock and weather of the selected clip (as recorded, or as the project sets them).
void applyClockWeather() {
  ProjectClip &pc = g_project->clips[size_t(g_index)];
  const Clip &c = *g_clip;
  int h = pc.hour >= 0 ? pc.hour : c.header.hour, m = pc.hour >= 0 ? pc.minute : c.header.minute;
  nat::setClock(h, m, 0);
  nat::pauseClock(true);
  uint32_t weather = pc.weather >= 0 ? uint32_t(pc.weather) : c.header.weather;
  // SET_WEATHER_TYPE(hash, now, persist, ...) as Simple Camera's world.cpp uses it on 1.0.2.1.
  if (weather) MISC::SET_WEATHER_TYPE(weather, TRUE, TRUE, FALSE, 0.0f, 2, FALSE);
}

int slotOf(const std::string &path) {
  for (size_t i = 0; i < g_paths.size(); ++i)
    if (g_paths[i] == path) return int(i);
  return -1;
}

// Reads the recordings of the project that aren't there yet.
std::vector<const Clip *> readMissing(const Project &p) {
  std::vector<const Clip *> list;
  for (const ProjectClip &pc : p.clips) {
    if (slotOf(pc.path) >= 0) continue;
    input::keepAlive(); // a long recording takes a while to read
    auto c = std::make_unique<Clip>();
    if (!loadClip(pc.path, *c)) {
      game::log("session: can't read %s", pc.path.c_str());
      c->frames.clear();
    }
    if (paths::iniInt("FillBones", 1) == 1) {
      const ULONGLONG from = GetTickCount64();
      const detail::Tally d = detail::fill(*c);
      if (d.people)
        game::log("session: %d people were recorded in little detail for a while (%d poses): %zu bones filled in, %zu left to the game, %llu ms",
                  d.people, d.frames, d.filled, d.live, GetTickCount64() - from);
    }
    list.push_back(c.get());
    g_paths.push_back(pc.path);
    g_clips.push_back(std::move(c));
  }
  return list;
}

void clearAreas(const std::vector<const Clip *> &list) {
  for (const Clip *c : list)
    if (!c->frames.empty())
      nat::clearArea(game::vec(c->header.origin[0], c->header.origin[1], c->header.origin[2]), 80.f);
}

// Shows a staged clip of the project. False if it couldn't be read.
bool choose(Project &p, int idx, void (*progress)(float)) {
  const int slot = slotOf(p.clips[size_t(idx)].path);
  if (slot < 0 || g_clips[size_t(slot)]->frames.empty()) return false;
  g_project = &p;
  g_index = idx;
  g_id = p.clips[size_t(idx)].id;
  g_clip = g_clips[size_t(slot)].get();
  replay::select(slot, progress);
  applyClockWeather();
  resetFollowers();
  return true;
}

} // namespace

bool open(Project &p, int idx, void (*progress)(float)) {
  if (idx < 0 || idx >= int(p.clips.size())) return false;
  if (g_open && g_project == &p) {
    const std::vector<const Clip *> more = readMissing(p);
    bool ready = more.empty(); // all staged: the timeline moves on to another clip at once
    if (!ready) {
      clearAreas(more);
      ready = replay::add(more, progress);
      if (!ready) game::log("session: too few stand-ins left for the added clips; placing all of them again");
    }
    if (ready) {
      if (choose(p, idx, progress)) return true;
      // Back to the clip shown before, if it is still in its place.
      if (g_index >= int(p.clips.size()) || p.clips[size_t(g_index)].id != g_id || !choose(p, g_index, progress)) close();
      return false;
    }
  }
  close();
  // The player's ped is an actor: no walking, phone or weapons while it plays,
  // nor while the clips load.
  g_hadControl = nat::playerControlOn();
  nat::playerControl(false);
  g_clips.clear();
  g_paths.clear();
  const std::vector<const Clip *> list = readMissing(p);
  const int slot = slotOf(p.clips[size_t(idx)].path);
  bool ok = !g_clips[size_t(slot)]->frames.empty();
  if (ok) {
    clearAreas(list);
    ok = replay::stage(list, progress);
    if (!ok) replay::unstage();
  }
  if (!ok) {
    g_clips.clear();
    g_paths.clear();
    if (g_hadControl) nat::playerControl(true);
    return false;
  }
  choose(p, idx, progress);

  // The script camera: Simple Camera's free cam (no collision, no range limit).
  g_HidePlayer = false;     // the player is an actor now
  g_FollowMode = 0;
  g_StreamAroundCamera = true;
  if (!g_FreeCamActive) InitFreeCamera();
  g_camUp = true;
  g_open = true;
  return true;
}

void close() {
  sound::release();
  if (!g_open) return;
  effects::clear();
  camtrack::clearLights();
  replay::unstage();
  for (float &v : g_PushOffset) v = 0.f;
  camdrive::setExact(false);
  if (g_camUp) DestroyFreeCamera();
  g_camUp = false;
  if (g_hadControl) nat::playerControl(true);
  nat::pauseClock(false);
  nat::timeScale(1.0f);
  nat::clearFocus();
  g_open = false;
  g_index = -1;
  g_project = nullptr;
  g_clip = nullptr;
  g_clips.clear();
  g_paths.clear();
}

bool isOpen() { return g_open; }
int index() { return g_index; }
ProjectClip *pclip() { return g_open ? &g_project->clips[size_t(g_index)] : nullptr; }
const Clip *clip() { return g_open ? g_clip : nullptr; }
// The first sample is taken a moment after recording starts (about 0.04 s);
// starting at 0 held the picture still for the first frame or two.
float firstSample(const Clip &c) { return c.frames.empty() ? 0.f : fmaxf(0.f, c.frames.front().t); }
float first() { return g_open ? firstSample(*clip()) : 0.f; }
float start() { return g_open ? fmaxf(firstSample(*clip()), pclip()->in) : 0.f; }
float end() {
  if (!g_open) return 0.f;
  float d = clip()->duration();
  return pclip()->out > 0 && pclip()->out < d ? pclip()->out : d;
}

const Clip *clipAt(int i) {
  if (!g_open || i < 0 || i >= int(g_project->clips.size())) return nullptr;
  const int slot = slotOf(g_project->clips[size_t(i)].path);
  return slot < 0 || g_clips[size_t(slot)]->frames.empty() ? nullptr : g_clips[size_t(slot)].get();
}
float startOf(int i) { const Clip *c = clipAt(i); return c ? fmaxf(firstSample(*c), g_project->clips[size_t(i)].in) : 0.f; }
float endOf(int i) {
  const Clip *c = clipAt(i);
  if (!c) return 0.f;
  float d = c->duration(), out = g_project->clips[size_t(i)].out;
  return out > 0 && out < d ? out : d;
}

void keepClean() {
  nat::densityThisFrame(0.f, 0.f);
  nat::gameHud(false);
}

void restoreWorld() {
  nat::gameHud(true);
  RestoreGameHud();
}

namespace {
bool g_hidePlayer = false;
CamMode g_liveMode = CamMode::Free;
int g_liveTarget = -1;
Keyframe g_live;
bool g_liveFresh = false; // g_live came from a saved view: nothing has moved yet
Vector3 g_liveSet{};
float g_liveP = 0, g_liveY = 0, g_liveR = 0;
bool g_hold = false;
float angleOff(float a, float b) { return fabsf(fmodf(a - b + 540.f, 360.f) - 180.f); }
} // namespace

void setHold(bool on) { g_hold = on; }

bool ridingAt(uint32_t id, float t) {
  const Clip *c = clip();
  if (!c || c->frames.empty()) return false;
  for (const Sample &s : c->frames[c->frameAt(t)].samples)
    if (s.entity == id) return s.vehicle != 0xFFFF;
  return false;
}

bool defaultCamera(float t, camtrack::Pose &out) {
  Vector3 tp;
  float th = 0;
  for (const auto &tg : replay::targets())
    if (tg.kind == EntityKind::Player && replay::targetPose(tg.id, t, tp, th)) {
      float h = th * game::kDeg2Rad;
      float back = ridingAt(tg.id, t) ? 6.5f : 5.f; // a car fills the picture at 5 m
      out.pos = game::vec(tp.x + sinf(h) * back, tp.y - cosf(h) * back, tp.z + 1.6f);
      out.pitch = -8.f;
      out.yaw = th;
      return true;
    }
  return false;
}

void setLive(CamMode mode, int target) {
  if (mode != g_liveMode || target != g_liveTarget) g_haveLive = false; // re-anchor to the new target
  g_liveMode = mode;
  g_liveTarget = target;
}

// A saved view used to be turned into a place in the world first and taken from
// there again. Its car still stood at the end of the last clip then, so the
// camera ended up tens of metres from it, swinging with every tilt of the car
// and through the road.
void setLiveKey(const Keyframe &view, float t) {
  camtrack::Pose p;
  setLive(view.mode, view.target);
  if (camtrack::resolveKey(view, t, p)) setCamera(p);
  if (view.mode == CamMode::Free) return;
  g_live = view;
  g_haveLive = g_liveFresh = true;
}

// Whom the camera moves with at time t: -1 = nobody (it stands or flies free).
static int boundTo(const ProjectClip &pc, float t, bool keyed) {
  auto of = [](CamMode m, int target) {
    const bool rides = m == CamMode::Mounted || m == CamMode::Follow || m == CamMode::Chase;
    return rides ? std::max(0, target) : -1;
  };
  if (!keyed) return of(g_liveMode, g_liveTarget);
  size_t i = 0;
  while (i + 1 < pc.keys.size() && pc.keys[i + 1].t <= t) ++i;
  const int here = of(pc.keys[i].mode, pc.keys[i].target);
  if (here >= 0 || t <= pc.keys[i].t || i + 1 >= pc.keys.size()) return here;
  return of(pc.keys[i + 1].mode, pc.keys[i + 1].target);
}

// Playing, the car drives on between our tick and the picture, and the camera
// thread went on by a guess of its own: metres apart at speed, and never the
// same twice. Exports have neither. Hung on the car, the camera goes with it.
static void ride(int target, bool playing) {
  static const bool s_on = paths::iniInt("RideWithTarget", 1) == 1;
  camdrive::setExact(target >= 0);
  if (target < 0 || !playing || g_hold || !s_on) return;
#ifndef _WIN32
  // Not on Linux. The game takes every change of an attached camera's offset for a cut (0x322B840 sets the
  // camera's cut bits), and following, it changes on every frame: PengVIn's frame generation went off, the
  // upscaler began anew each frame, and things flickered and left trails (12-31). Attached or not, the
  // picture was taken from exactly where we had asked.
  return;
#endif
  Entity e = replay::actorOf(uint32_t(target));
  if (!nat::exists(e)) return;
  if (nat::inAnyVehicle(e)) {
    const Entity car = PED::GET_VEHICLE_PED_IS_USING(e, FALSE);
    if (nat::exists(car)) e = car;
  }
  RideNextPush(e);
}

// Handheld movement, from the pose that is about to be pushed.
static void setShake(float t, float amount, float yaw, float fov) {
  const shake::Offset o = shake::at(t, amount, fov);
  const float h = yaw * game::kDeg2Rad;
  g_PushOffset[0] = cosf(h) * o.right;
  g_PushOffset[1] = sinf(h) * o.right;
  g_PushOffset[2] = o.up;
  g_PushOffset[3] = o.pitch;
  g_PushOffset[4] = o.roll;
  g_PushOffset[5] = o.yaw;
}

camtrack::Pose show(float t, bool playing, bool freeCam) {
  camtrack::Pose pose;
  if (!g_open) return pose;
  ProjectClip &pc = *pclip();
  if (nat::playerControlOn()) nat::playerControl(false); // scripts (phone, missions) may hand it back
  if (pc.hideAmbient) {
    keepClean();
    // Only what was recorded belongs in the clip: once a second, clear the
    // game's own traffic and passers-by around the camera wherever it flies
    // (actors are mission entities, which CLEAR_AREA leaves alone).
    static ULONGLONG s_nextSweep = 0;
    if (GetTickCount64() >= s_nextSweep) {
      s_nextSweep = GetTickCount64() + 1000;
      float r = 0;
      Vector3 cp;
      float pitch = 0, yaw = 0;
      GetCameraState(cp.x, cp.y, cp.z, pitch, yaw, r);
      nat::clearArea(cp, 150.f);
    }
    replay::hideAmbient(); // what CLEAR_AREA leaves (parked, in view, frozen)
  } else {
    nat::gameHud(false);
  }
  // People and cars in more detail farther off, where speed doesn't matter.
  static const float s_detail = paths::iniFloat("DetailScale", 2.f);
  if ((g_hold || !playing) && s_detail > 1.f) nat::lodScaleThisFrame(fminf(s_detail, 4.f));
  // How far the one followed went on by itself since it was placed (for the log below).
  static Entity s_placed;
  static Vector3 s_placedAt{};
  float strayed = -1.f;
  if (playing && nat::exists(s_placed)) {
    const Vector3 n = nat::coords(s_placed);
    strayed = sqrtf((n.x - s_placedAt.x) * (n.x - s_placedAt.x) + (n.y - s_placedAt.y) * (n.y - s_placedAt.y) + (n.z - s_placedAt.z) * (n.z - s_placedAt.z));
  }
  s_placed = Entity{};
  replay::apply(t, playing);
  if (playing) {
    const int on = boundTo(pc, t, !freeCam && !pc.keys.empty());
    Entity e = on >= 0 ? replay::actorOf(uint32_t(on)) : Entity{};
    if (nat::exists(e) && nat::inAnyVehicle(e)) e = nat::vehicleOf(e);
    if (nat::exists(e)) {
      s_placed = e;
      s_placedAt = nat::coords(e);
    }
  }
  const Clip &clip = *g_clip;
  if (pc.hour < 0 || pc.weather < 0) // the clock and weather as they were at this moment of the recording
    if (const ClipEvent *w = clip.eventAt(kEvWorld, 0xFFFF, t)) {
      int minutes = int(w->v[0] * 60.f + 0.5f) % (24 * 60);
      if (pc.hour < 0 && minutes != g_lastMinute) {
        nat::setClock(minutes / 60, minutes % 60, 0);
        g_lastMinute = minutes;
      }
      uint32_t wh = evBits(*w, 1);
      if (pc.weather < 0 && wh && wh != g_lastWeather) {
        MISC::SET_WEATHER_TYPE(wh, g_lastWeather == 0, TRUE, FALSE, 0.0f, 2, FALSE); // later changes blend in
        g_lastWeather = wh;
      }
    }

  bool keyed = !freeCam && camtrack::evaluate(pc, t, pose);
  if (!keyed && g_liveMode == CamMode::Free) camdrive::setExact(false);
  if (keyed) {
    setShake(t, pose.s.shake, pose.yaw, pose.s.fov);
    SetCameraStateFromSequence(pose.pos.x, pose.pos.y, pose.pos.z, pose.pitch, pose.yaw, pose.s.roll, pose.s.fov);
    ride(boundTo(pc, t, true), playing);
    SequencePushToEngine(game::tickWallDt());
  } else {
    // Flying: Simple Camera's free-cam input (mouse/keys/pad), settings from the
    // keyframe nearest the playhead (or defaults) so the look stays put.
    // Exporting, the keys and mouse must not move it.
    {
      float x, y, z, p, yaw, r;
      GetCameraState(x, y, z, p, yaw, r);
      setShake(t, pc.look.shake, yaw, g_CamFOV);
    }
    if (!g_hold && g_input) UpdateFreeCamera(); // held steady while it is being flown
    else if (!g_hold) SequencePushToEngine(0.f); // held still: the menu's FOV and roll still show
    float p = 0, y = 0, r = 0;
    GetCameraState(pose.pos.x, pose.pos.y, pose.pos.z, p, y, r);
    float gp[3], gr[3], gfov = 0;
    if (g_liveMode != CamMode::Free) g_gameCam = false; // following a target instead
    if (g_gameCam && clip.cameraAt(t, gp, gr, gfov)) {
      // Moved since we set it: the user is flying, so the game camera lets go.
      // While paused the pose is set once and left alone, so slow moves add up:
      // set again every tick, a camera at 3 cm a frame never got away from it.
      bool moved = fabsf(pose.pos.x - g_gcSet[0]) + fabsf(pose.pos.y - g_gcSet[1]) + fabsf(pose.pos.z - g_gcSet[2]) > 0.01f ||
                   fabsf(p - g_gcSet[3]) > 0.2f || angleOff(y, g_gcSet[4]) > 0.2f || angleOff(r, g_gcSet[5]) > 0.2f ||
                   fabsf(g_CamFOV - g_gcSet[6]) > 0.05f;
      // Only while paused and flying (freeCam): playing and exporting never let go.
      if (g_gcHave && freeCam && moved) {
        g_gameCam = false;
        game::log("camera: yours from here (was the recorded game camera)");
      } else if (!g_gcHave || !freeCam || t != g_gcT) {
        FreeCam_SetPose(gp[0], gp[1], gp[2], gr[0], gr[2], gr[1], gfov);
        pose.pos = game::vec(gp[0], gp[1], gp[2]);
        p = gr[0];
        y = gr[2];
        r = gr[1];
        g_CamFOV = gfov;
        g_gcSet[0] = gp[0]; g_gcSet[1] = gp[1]; g_gcSet[2] = gp[2]; g_gcSet[3] = p; g_gcSet[4] = y;
        g_gcSet[5] = r; g_gcSet[6] = gfov;
        g_gcT = t;
        if (!g_hold) SequencePushToEngine(0.f); // this tick, not the next
        g_gcHave = true;
      }
    }
    if (g_liveMode != CamMode::Free) {
      // The user's camera, held in the target's frame: flying moves the
      // offset, and with no input the camera rides along with the target.
      float d = fabsf(pose.pos.x - g_liveSet.x) + fabsf(pose.pos.y - g_liveSet.y) + fabsf(pose.pos.z - g_liveSet.z);
      bool moved = d > 0.01f || fabsf(p - g_liveP) > 0.05f || angleOff(y, g_liveY) > 0.05f || angleOff(r, g_liveR) > 0.05f;
      if (!g_haveLive || (moved && !g_hold && !g_liveFresh)) {
        Settings ls;
        ls.roll = r;
        g_live = camtrack::capture(pose.pos, p, y, ls, g_liveMode, g_liveTarget, t);
        g_haveLive = true;
      }
      g_liveFresh = false;
      camtrack::Pose lp;
      if (g_live.mode != CamMode::Free && camtrack::resolveKey(g_live, t, lp)) {
        FreeCam_SetPose(lp.pos.x, lp.pos.y, lp.pos.z, lp.pitch, lp.yaw, lp.s.roll, g_CamFOV);
        ride(boundTo(pc, t, false), playing);
        if (!g_hold) SequencePushToEngine(0.f); // this tick, or it trails a moving target by a frame
        pose.pos = lp.pos;
        p = lp.pitch;
        y = lp.yaw;
        r = lp.s.roll;
      }
      g_liveSet = pose.pos;
      g_liveP = p;
      g_liveY = y;
      g_liveR = r;
    } else {
      g_haveLive = false;
    }
    pose.pitch = p;
    pose.yaw = y;
    pose.s = pc.look;
    if (g_hold) SequencePushToEngine(0.f);
    pose.s.fov = g_CamFOV;
    pose.s.roll = r;
  }
  // Now and then while it plays: where the camera should have been, and where the game drew it from.
  static Vector3 s_asked{};
  static bool s_was = false;
  static ULONGLONG s_sayAt = 0;
  static int s_said = 0;
  if (playing && s_was && !g_hold && s_said < 60 && GetTickCount64() >= s_sayAt) {
    s_sayAt = GetTickCount64() + 500;
    ++s_said;
    const int on = boundTo(pc, t, keyed);
    const Vector3 r = CAM::GET_FINAL_RENDERED_CAM_COORD();
    Vector3 tp{};
    float th = 0;
    if (on >= 0) replay::targetPose(uint32_t(on), t, tp, th);
    game::log("camera: playing t %.2f, %s, with %d at %.1f %.1f %.1f; asked %.1f %.1f %.1f, drawn from %.1f %.1f %.1f; it went on %.2f m by itself in %.0f ms", t,
              keyed ? "keyframes" : "no keyframes", on, tp.x, tp.y, tp.z, s_asked.x, s_asked.y, s_asked.z, r.x, r.y, r.z, strayed,
              game::tickWallDt() * 1000.f);
  }
  s_asked = pose.pos;
  s_was = playing;
  nat::focusAt(pose.pos); // stream the world around the camera wherever it is
  effects::apply(pose.s, FreeCam_Handle());
  camtrack::drawLights(pc, t, pose);
  if (g_hidePlayer) playervis::hide(game::playerPed()); // after the actors are placed (they show the player)
  return pose;
}

void setInput(bool on) { g_input = on; }
void refreshWorld() {
  if (!g_open) return;
  g_lastMinute = -1;
  g_lastWeather = 0;
  applyClockWeather();
}

bool gameCamera() { return g_gameCam; }
bool recordedCamera(float t, camtrack::Pose &out) {
  float p[3], r[3], f;
  if (!g_open || !g_clip->cameraAt(t, p, r, f)) return false;
  out.pos = game::vec(p[0], p[1], p[2]);
  out.pitch = r[0];
  out.yaw = r[2];
  out.s.roll = r[1];
  out.s.fov = f;
  return true;
}
bool hasGameCamera() {
  float a[3], b[3], f;
  return g_open && g_clip->cameraAt(0, a, b, f);
}
void setGameCamera(bool on) {
  g_gameCam = on && hasGameCamera();
  g_gcHave = false;
}

void setHidePlayer(bool hide) {
  if (g_hidePlayer && !hide) playervis::show(game::playerPed());
  g_hidePlayer = hide;
}

void cameraState(Vector3 &pos, float &pitch, float &yaw) {
  float r = 0;
  GetCameraState(pos.x, pos.y, pos.z, pitch, yaw, r);
}

void setCamera(const camtrack::Pose &p) {
  FreeCam_SetPose(p.pos.x, p.pos.y, p.pos.z, p.pitch, p.yaw, p.s.roll, p.s.fov);
}

int camHandle() { return FreeCam_Handle(); }

} // namespace ve::session
