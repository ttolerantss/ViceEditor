// ViceEditor - re-staging a project's clips (see replay.h).
#include "replay.h"
#include "../input.h"
#include "actions.h"
#include "animals.h"
#include "nat.h"
#include "paths.h"
#include "playervis.h"
#include "posehook.h"
#include "wheels.h"
#include "climb.h"
#include "facehook.h"
#include "shots.h"
#include "ground.h"
#include "smoke.h"
#include "tyremarks.h"

#include <algorithm>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <string>

namespace ve::replay {
namespace {

struct Actor {
  uint32_t id = 0;
  EntityKind kind = EntityKind::Ped;
  Entity handle;
  bool spawned = false;   // ours to delete (the player and their car are borrowed)
  bool shared = false;    // also plays in an earlier clip of the project: made and dressed there
  bool borrowed = false;  // a live ped of the same model (a companion such as Lucia), put back after
  bool lost = false;      // gone, and couldn't be made again
  int poseSlot = -1;      // driven only while its clip is active
  uint64_t poseState = 0; // the pose state that slot drives
  uint64_t armsState = 0; // the one arms were read from
  uint32_t armsKey = 0;   // the bone group they are in
  arms::Skeleton arms;    // the player: put back to the shoulders after first person
  int poseCheck = 0;      // ticks until it is looked up again
  bool slides = false;    // peds: walked about, but no movement was recorded: not shown
  ULONGLONG engineAt = 0; // vehicles: when the engine was last switched
  int engineSet = 0;      // and how often
  bool inVehicle = false;
  int seatTicks = 0, seatTries = 0; // asked for the seat, not in it yet
  int leaving = 0;                  // ticks left to see that they really got out
  bool restFirst = false; // vehicles: parked when first recorded: it stood there before, too
  bool restLast = false;  // and when last recorded
  bool lightsSet = false; // vehicles: light groups set from the clip (released on unstage)
  uint32_t lightBits = 0; // vehicles: the groups last set on
  ULONGLONG lightsAt = 0; // vehicles: when to look whether they still are
  int lightFails = 0;     // looks in a row that found them changed
  bool lightsHeld = false; // the game switched them again and again: set every tick
  bool stateSet = false;  // vehicles: doors / damage / dirt set from the clip; peds: weapon
  uint8_t doors[8] = {};
  uint8_t doorFails[8] = {};  // times a door was found shut although it was just opened
  uint32_t glass = 0;     // windows still to break
  int glassTick = -1;     // ticks spent on them, -1 = not started
  uint32_t damage = 0;    // windows | tyres << 8 | doors off << 16 | siren << 24, as set
  uint32_t weapon = 0;
  std::vector<float> steer;  // vehicles: steering at each clip frame, smoothed
  std::vector<float> travel; // vehicles: metres rolled forward by each clip frame (wheel angle)
  // Vehicles: each wheel as recorded, where the clip has it (the player's car).
  struct Wheels { float t, angle[wheels::kMaxWheels], spin[wheels::kMaxWheels]; };
  std::vector<Wheels> wheel;
  std::vector<std::pair<float, wheels::Springs>> springs; // by time, clips from 0.1.4 on
  struct Smoke { int fx = 0; uint32_t name = 0; int tries = 0; ULONGLONG next = 0; float heat = smoke::kStart, at = -1.f; };
  Smoke smoke[4];            // vehicles: from each wheel that spins faster than it rolls
  // Vehicles: the ground under each wheel, and what is thrown up from it: by
  // rolling (0) and by slipping (1).
  struct Dust {
    struct Fx { int fx = 0; uint32_t name = 0; int tries = 0; ULONGLONG next = 0; } fx[2];
    dust::Rule rule;
    bool known = false, looked = false;
    float at[3] = {};
  };
  Dust dust[4];
  int spots = -1;            // vehicles: wheels that can do so, 4 or 2 (a bike), 0 = none, -1 = not looked for
  float spot[4][3] = {};     // each one's middle, on the car's own axes
  float touch[4][3] = {};    // vehicles: where each tyre meets the road, on the car's own axes
  bool touchKnown = false;
  std::vector<tyremarks::Mark> marks; // vehicles: the rubber it leaves, in order of time
  bool marksKnown = false;
  tyremarks::Layer layer;
  ULONGLONG layerAt = 0;
  bool comesIn = false, goesOut = false; // vehicles: drove into / out of the recorded area on a straight course
  bool shown = false;        // vehicles: placed this tick
  std::vector<climb::Climb> climbs; // peds: getting in and out of vehicles
  float seat[3] = {};        // their place in the vehicle, seen live
  bool seatKnown = false;
  bool solid = false;        // peds: can be hit, while a bullet comes their way
  ULONGLONG weaponAt = 0;    // peds: when the weapon was last put in the hand
};

float g_ownDirt = -1.f; // how dirty the player's own car really is; < 0: not touched

// A car's recorded condition at the playhead: doors, dirt, and on
// our own stand-ins the damage (windows, tyres, doors off), which can only be
// undone by repairing the whole car, so going back before it repairs and re-applies.
void applyVehicleState(Actor &a, const ClipEvent &e, const ClipEvent *next, float t, uint32_t windowBase) {
  // Between two readings a door swings. The next one tells how far it had got;
  // the change took place within the last quarter second before it.
  float swing = 0.f;
  if (next) {
    const float from = fmaxf(e.t, next->t - 0.25f);
    if (t > from && next->t > from) swing = fminf(1.f, (t - from) / (next->t - from));
  }
  for (int d = 0; d < 8; ++d) {
    const float now = float(evDoor(e, d)), then = next ? float(evDoor(*next, d)) : now;
    const uint8_t ang = uint8_t(now + (then - now) * swing + 0.5f);
    if (ang < 4) {
      if (!a.stateSet || a.doors[d] >= 4) nat::doorShut(a.handle, d, true);
      a.doors[d] = ang;
      a.doorFails[d] = 0;
      continue;
    }
    // Again on every frame: the game holds an angle it is given for a moment
    // only, then shuts the door. Where that isn't enough, its own "open" is used.
    if (a.stateSet && a.doors[d] >= 40 && a.doors[d] != 0xFF && a.doorFails[d] < 5) {
      const float is = nat::doorAngle(a.handle, d);
      a.doorFails[d] = is < float(a.doors[d]) / 255.f * 0.5f ? uint8_t(a.doorFails[d] + 1) : uint8_t(0);
      static int s_logged = 0;
      if (a.doorFails[d] == 5 && s_logged++ < 12)
        game::log("replay: car %u door %d stays at %.2f when set to %.2f; opened the game's way", a.id, d, is, float(a.doors[d]) / 255.f);
    }
    if (a.doorFails[d] >= 5) {
      if (ang >= 90) nat::doorOpen(a.handle, d);
      else nat::doorShut(a.handle, d, true);
    } else {
      nat::doorControl(a.handle, d, 0, float(ang) / 255.f);
    }
    a.doors[d] = ang == 0xFF ? 0xFE : ang; // 0xFF: "not known" (after a repair)
  }
  if (!a.spawned) { // the player's own car: no damage written to it; its dirt is put back afterwards
    if (g_ownDirt < 0.f) g_ownDirt = nat::dirt(a.handle);
    nat::setDirt(a.handle, e.v[1]);
    a.stateSet = true;
    return;
  }
  uint32_t bits = evBits(e, 4) & ~windowBase, dmg = bits & 0x00FFFFFFu; // windows open / missing from the start aren't damage
  if (a.stateSet && (a.damage & 0x00FFFFFFu & ~dmg)) { // scrubbed back past damage: repair, then re-apply
    nat::vehicleFixed(a.handle);
    a.damage &= 0xFF000000u;
    a.glass = 0;
    for (int d = 0; d < 8; ++d) a.doors[d] = 0xFF; // repairing shuts the doors
  }
  uint32_t add = dmg & ~(a.damage & 0x00FFFFFFu);
  for (int i = 0; i < 8; ++i) {
    if (add & (1u << i)) {
      a.glass |= 1u << i;
      a.glassTick = -1;
    }
    if (add & (1u << (8 + i))) nat::burstTyre(a.handle, i);
    if (add & (1u << (16 + i))) nat::breakDoor(a.handle, i);
  }
  bool siren = (bits >> 24) & 1;
  if (!a.stateSet || siren != bool((a.damage >> 24) & 1)) nat::setSiren(a.handle, siren);
  a.damage = bits;
  nat::setDirt(a.handle, e.v[1]);
  a.stateSet = true;
}

// The game breaks a window by hitting its glass, and our stand-ins can't be hit:
// so the car is solid while one breaks. Glass that still stands after three
// blows is taken out. Every tick while a.glass isn't empty.
void breakGlass(Actor &a) {
  if (!a.glass && a.glassTick < 0) return;
  auto solid = [&](bool on) {
    ENTITY::SET_ENTITY_COMPLETELY_DISABLE_COLLISION(a.handle, on ? TRUE : FALSE, TRUE);
    nat::collision(a.handle, on);
  };
  if (!a.glass) {
    solid(false);
    a.glassTick = -1;
    return;
  }
  static int s_logged = 0;
  if (a.glassTick < 0) {
    solid(true); // felt from the next tick on
    a.glassTick = 0;
    return;
  }
  const int tick = a.glassTick++;
  for (int i = 0; i < 8; ++i) {
    const uint32_t m = 1u << i;
    if (!(a.glass & m)) continue;
    const bool intact = nat::windowIntact(a.handle, i);
    if (!intact || tick > 26) {
      a.glass &= ~m;
      if (s_logged++ < 40)
        game::log("replay: car %u window %d %s after %d ticks", a.id, i, intact ? "would not break" : (tick > 24 ? "taken out" : "broken"), tick);
    } else if (tick == 24) {
      nat::removeWindow(a.handle, i);
    } else if (tick < 24 && tick % 8 == 0) {
      solid(true);
      nat::smashWindow(a.handle, i);
    }
  }
}

struct Stage {
  const Clip *clip = nullptr;
  std::vector<Actor> actors;
  std::vector<Target> targets;
  std::vector<std::unique_ptr<std::string>> labels; // stable c_str() for targets
  std::vector<shots::Shot> shots; // in time order
  bool dressed = false; // shown before: everyone's clothes were put on once more
};

std::vector<Stage> g_stages;
int g_active = -1;
bool g_staged = false;
const std::vector<Target> g_noTargets;

// The player's own state, given back on unstage.
Vector3 g_playerPos{};
float g_playerHeading = 0;
Entity g_playerVehicle;
Vector3 g_playerCarPos{};
float g_playerCarHeading = 0;
bool g_playerCarUsed = false; // the player's car plays a recorded one
bool g_replayWeapons = true;   // ReplayWeapons: equip what each ped held (when they have it)
uint32_t g_playerWeapon = 0;   // the player's weapon when the editor opened, given back on close
int g_playerSeat = -2;         // the player's seat in it when the editor opened (-1 driver)
bool g_playerMoved = false;   // stage() stood the player at a clip start

Stage *cur() { return g_active >= 0 && g_active < int(g_stages.size()) ? &g_stages[size_t(g_active)] : nullptr; }

float lerp(float a, float b, float k) { return a + (b - a) * k; }
float lerpAngle(float a, float b, float k) {
  float d = fmodf(b - a + 540.f, 360.f) - 180.f;
  return a + d * k;
}

const Sample *find(const ClipFrame &f, uint32_t id, size_t *index = nullptr) {
  for (size_t i = 0; i < f.samples.size(); ++i)
    if (f.samples[i].entity == id) {
      if (index) *index = i;
      return &f.samples[i];
    }
  return nullptr;
}

// The entity's state at t: two neighbouring samples blended by k.
struct Blend {
  const Sample *a = nullptr, *b = nullptr;
  const PoseFrame *pa = nullptr, *pb = nullptr;
  float k = 0, ta = 0, tb = 0; // when the two were taken
};
bool blendAt(const Clip &c, uint32_t id, float t, Blend &out) {
  if (c.frames.empty()) return false;
  size_t i = c.frameAt(t);
  size_t j = i + 1 < c.frames.size() ? i + 1 : i;
  size_t ia = 0, ib = 0;
  out.a = find(c.frames[i], id, &ia);
  out.b = find(c.frames[j], id, &ib);
  if (!out.a && !out.b) return false;
  if (!out.a) { out.a = out.b; ia = ib; i = j; }
  if (!out.b) { out.b = out.a; ib = ia; j = i; }
  float t0 = c.frames[i].t, t1 = c.frames[j].t;
  out.ta = t0;
  out.tb = t1;
  out.k = t1 > t0 ? fminf(1.f, fmaxf(0.f, (t - t0) / (t1 - t0))) : 0.f;
  out.pa = ia < c.frames[i].poses.size() ? &c.frames[i].poses[ia] : nullptr;
  out.pb = ib < c.frames[j].poses.size() ? &c.frames[j].poses[ib] : nullptr;
  return true;
}

Vector3 forwardOf(const float rot[3]) { // pitch, roll, yaw
  float p = rot[0] * game::kDeg2Rad, y = rot[2] * game::kDeg2Rad;
  return game::vec(-sinf(y) * cosf(p), cosf(y) * cosf(p), sinf(p));
}

// How far a vehicle has rolled forward by each frame (backwards counts down).
std::vector<float> travelOf(const Clip &c, uint32_t id) {
  std::vector<float> out(c.frames.size(), 0.f);
  const Sample *last = nullptr;
  float sum = 0.f;
  for (size_t f = 0; f < c.frames.size(); ++f) {
    if (const Sample *s = find(c.frames[f], id)) {
      if (last) {
        Vector3 d = game::vec(s->pos[0] - last->pos[0], s->pos[1] - last->pos[1], s->pos[2] - last->pos[2]);
        Vector3 a = forwardOf(last->rot), b = forwardOf(s->rot);
        float step = 0.5f * (d.x * (a.x + b.x) + d.y * (a.y + b.y) + d.z * (a.z + b.z));
        if (fabsf(step) < 30.f) sum += step; // farther in one sample is a teleport
      }
      last = s;
    }
    out[f] = sum;
  }
  return out;
}

// Steering at every frame. New clips have it in each sample. Older ones have an
// event whenever it had changed, looked at about four times a second: played as
// steps, the wheels jumped. Those are joined up, then all of it is smoothed over
// about a sixth of a second each way (the value is the driver's input, which on
// keys and sticks jumps from side to side faster than wheels turn).
std::vector<float> steerOf(const Clip &c, uint32_t id) {
  constexpr float kPoll = 0.27f, kReach = 0.16f;
  const size_t n = c.frames.size();
  std::vector<float> raw(n, 0.f), out(n, 0.f);
  std::vector<const ClipEvent *> ev;
  for (const ClipEvent &e : c.events)
    if (e.kind == kEvVehicle && e.entity == id && (e.flags & 1)) ev.push_back(&e);
  size_t next = 0;
  float held = 0.f;
  for (size_t f = 0; f < n; ++f) {
    const float t = c.frames[f].t;
    while (next < ev.size() && ev[next]->t <= t) ++next;
    if (const Sample *s = find(c.frames[f], id)) {
      if ((s->flags & kSampleSteerRead) || ev.empty()) held = s->steer;
      else {
        const ClipEvent *a = ev[next ? next - 1 : 0];
        held = a->v[0];
        if (next && next < ev.size()) { // it held until the look before the next event, then changed
          const ClipEvent *b = ev[next];
          float from = fmaxf(a->t, b->t - kPoll);
          if (t > from && b->t > from) held = lerp(a->v[0], b->v[0], (t - from) / (b->t - from));
        }
      }
    }
    raw[f] = held;
  }
  for (size_t f = 0; f < n; ++f) {
    float sum = 0.f, weight = 0.f;
    auto add = [&](size_t i) {
      float w = 1.f - fabsf(c.frames[i].t - c.frames[f].t) / kReach;
      if (w <= 0.f) return false;
      sum += raw[i] * w;
      weight += w;
      return true;
    };
    for (size_t i = f + 1; i-- > 0 && add(i);) {}
    for (size_t i = f + 1; i < n && add(i); ++i) {}
    out[f] = weight > 0.f ? sum / weight : raw[f];
  }
  return out;
}

// The latest recorded pose of an entity at or before t (up to a second back).
// With none, the first one after: a ped's first sample or so never has a pose
// (capture starts a pass later), and the game's own animation showed there.
const PoseFrame *poseBefore(const Clip &c, uint32_t id, float t) {
  if (c.frames.empty()) return nullptr;
  size_t i = c.frameAt(t);
  for (size_t back = 0; back < 60 && back <= i; ++back) {
    const ClipFrame &f = c.frames[i - back];
    size_t ix = 0;
    if (find(f, id, &ix) && ix < f.poses.size() && !f.poses[ix].bones.empty()) return &f.poses[ix];
  }
  for (size_t on = 1; on <= 12 && i + on < c.frames.size(); ++on) {
    const ClipFrame &f = c.frames[i + on];
    size_t ix = 0;
    if (find(f, id, &ix) && ix < f.poses.size() && !f.poses[ix].bones.empty()) return &f.poses[ix];
  }
  return nullptr;
}

void blendPose(const PoseFrame &a, const PoseFrame &b, float k, PoseFrame &out) {
  size_t n = a.bones.size();
  if (b.bones.size() != n) { out = a; return; }
  out.bones.resize(n);
  const bool sized = a.sizes.size() == n && b.sizes.size() == n;
  out.sizes.resize(sized ? n : 0);
  for (size_t i = 0; i < out.sizes.size(); ++i) {
    const PoseSize &x = a.sizes[i], &y = b.sizes[i];
    auto set = [](const PoseSize &z) { return z.s[0] != kSizeAtRest && z.s[0] != kLiveSize; };
    const bool rest = !set(x) || !set(y);
    for (int c = 0; c < 3; ++c)
      out.sizes[i].s[c] = rest ? (k < 0.5f ? x : y).s[c] : int16_t(lrintf(lerp(float(x.s[c]), float(y.s[c]), k)));
  }
  for (size_t i = 0; i < n; ++i) {
    const PoseBone &x = a.bones[i], &y = b.bones[i];
    // At rest in one of the two (a zero rotation, no position): the nearer one as it is.
    const PoseBone &near_ = k < 0.5f ? x : y;
    auto zero = [](const PoseBone &p) { return p.q[0] == kLiveQ || (!p.q[0] && !p.q[1] && !p.q[2] && !p.q[3]); };
    const bool restQ = zero(x) || zero(y), restT = !std::isfinite(x.t[0]) || !std::isfinite(y.t[0]);
    if (restQ) memcpy(out.bones[i].q, near_.q, sizeof(near_.q));
    if (restT) memcpy(out.bones[i].t, near_.t, sizeof(near_.t));
    float qa[4], qb[4];
    for (int c = 0; c < 4; ++c) { qa[c] = unpackUnit(x.q[c]); qb[c] = unpackUnit(y.q[c]); }
    float dot = qa[0] * qb[0] + qa[1] * qb[1] + qa[2] * qb[2] + qa[3] * qb[3];
    float sgn = dot < 0 ? -1.f : 1.f; // shortest way round
    float q[4], len = 0;
    for (int c = 0; c < 4; ++c) { q[c] = lerp(qa[c], qb[c] * sgn, k); len += q[c] * q[c]; }
    len = len > 1e-8f ? 1.f / sqrtf(len) : 0.f;
    for (int c = 0; c < 4 && !restQ; ++c) out.bones[i].q[c] = packUnit(q[c] * len);
    for (int c = 0; c < 3 && !restT; ++c) out.bones[i].t[c] = lerp(x.t[c], y.t[c], k);
  }
}

// Any clip's actor already (stand-ins are found by model near a spot, so a
// later search must skip what an earlier one took).
// Peds around the player when the editor opened, with where they were, so a
// recorded ped of the same model (a companion: Lucia beside Jason) is played
// by the real one instead of a stand-in, which the game won't make for story
// characters. Put back where they were (or in their seat) on close.
struct Borrowable {
  Entity ped;
  Vector3 pos;
  float heading = 0;
  Entity veh;
  int seat = -2;
  bool used = false;
  bool rider = false; // sat in the player's car: a companion, not a passer-by
};
std::vector<Borrowable> g_borrowable;

int seatOf(Entity ped, Entity veh) {
  for (int s = -1; s < 8; ++s)
    if (nat::pedInSeat(veh, s) == ped) return s;
  return -2;
}

std::vector<Entity> g_hidden; // the game's own entities hidden while staged

bool taken(const Entity &e) {
  for (const Stage &s : g_stages)
    for (const Actor &a : s.actors)
      if (a.handle == e) return true;
  return false;
}

// People and cars just made: the game takes some away again within seconds. When,
// and where they were, goes into the log.
struct Fresh { Entity e; uint64_t model = 0; ULONGLONG made = 0; Vector3 at{}; };
std::vector<Fresh> g_fresh;
void watchFresh() {
  static int s_told = 0;
  const ULONGLONG now = GetTickCount64();
  for (size_t i = 0; i < g_fresh.size();) {
    Fresh &f = g_fresh[i];
    if (nat::exists(f.e)) {
      f.at = nat::coords(f.e);
      if (now - f.made < 60000) { ++i; continue; }
    } else if (s_told++ < 40) {
      const Vector3 p = nat::coords(game::playerPed());
      game::log("replay: model %llX was gone %.1f s after it was made, %.0f m from the player, at %.1f %.1f %.1f",
                (unsigned long long)f.model, float(now - f.made) / 1000.f, hypotf(f.at.x - p.x, f.at.y - p.y), f.at.x, f.at.y, f.at.z);
    }
    g_fresh.erase(g_fresh.begin() + ptrdiff_t(i));
  }
}

// One frame while clips load. The editor's own loop stands still then, so what it
// does every frame to keep the game from the player is done here: without it the
// block on the keys lapsed after half a second, and the player walked, shot and
// opened the pause menu until the clip was there.
void idle() {
  input::keepAlive();
  actions::blockThisFrame();
  if (nat::playerControlOn()) nat::playerControl(false);
  nat::densityThisFrame(0.f, 0.f);
  watchFresh();
  scriptWait(0);
  input::keepAlive(); // that frame may have been a long one
}

// Spawning ----------------------------------------------------------------

// Where stand-ins are made: beside the player, never at their recorded spot.
// The new entity has no handle and is found in the player's nearby-entity
// lists, which only see a short way; a car made 400 m down the recorded
// route was never found. Once found, it is moved to its recorded place.
int g_spawnSeq = 0;
// A model that wouldn't load or appear isn't waited for again: at up to 13 s
// each, a few of them held the loading page for a minute.
std::vector<uint64_t> g_badModels, g_noShows;
bool badModel(uint64_t m) { return std::find(g_badModels.begin(), g_badModels.end(), m) != g_badModels.end(); }
bool giveUp(uint64_t m, const char *why, bool atOnce = true) {
  if (!atOnce && std::find(g_noShows.begin(), g_noShows.end(), m) == g_noShows.end()) { // it may have been the place
    g_noShows.push_back(m);
    game::log("replay: model %llX %s", (unsigned long long)m, why);
    return false;
  }
  g_badModels.push_back(m);
  game::log("replay: model %llX %s; left out from here on", (unsigned long long)m, why);
  return false;
}
ULONGLONG g_stageBy = 0; // passers-by and traffic only until then
Vector3 spawnPointNearPlayer() {
  Entity player = game::playerPed();
  Vector3 p = nat::coords(player);
  float a = float(g_spawnSeq++ * 3 % 8) * 0.785398f; // round the player, 8 spots, the next one well away from the last
  return game::vec(p.x + cosf(a) * 7.f, p.y + sinf(a) * 7.f, p.z + 0.5f);
}

void askModel(uint64_t model) { vh::invoke<void>(0x9DB903CF05D701C5ull, model, FALSE); } // REQUEST_MODEL
bool modelLoaded(uint64_t model) { return vh::invoke<bool>(0x622A2E49ED7C4747ull, model); } // HAS_MODEL_LOADED
bool loadModel(uint64_t model) {
  ULONGLONG until = GetTickCount64() + 5000;
  askModel(model);
  while (!modelLoaded(model)) {
    if (GetTickCount64() > until) return false;
    idle();
    askModel(model);
  }
  return true;
}

// Ours before it is moved: elsewhere, the game may take it for one of its own.
void keepNew(Entity e, uint64_t model, const Vector3 &target) {
  nat::missionEntity(e);
  nat::setCoords(e, target);
  g_fresh.push_back({e, model, GetTickCount64(), target});
}

// VISE::_CREATE_PED queues a ped with no handle; find it next to the spot by model.
bool spawnStandInPed(uint64_t model, const Vector3 &target, float headingDeg, Entity *out) {
  *out = Entity{};
  if (badModel(model)) return false;
  if (!loadModel(model)) return giveUp(model, "didn't load");
  Vector3 pos = spawnPointNearPlayer();
  ULONGLONG until = GetTickCount64() + 3000;
  std::vector<Entity> before; // those already here are the game's own (see spawnStandInVehicle)
  for (;;) {
    before = nat::nearbyPeds(game::playerPed());
    int r = vh::invoke<int>(nat::kViseCreatePed, model, pos, headingDeg * game::kDeg2Rad);
    if (r == 1) break;
    if (r < 0 || GetTickCount64() > until) return false;
    idle();
  }
  // Found among the peds near the player (who stands at the clip's start
  // while staging): the nearest one of this model that isn't an actor yet.
  until = GetTickCount64() + 5000;
  while (GetTickCount64() < until) {
    idle();
    float best = 6.0f;
    for (const Entity &p : nat::nearbyPeds(game::playerPed())) {
      if (nat::model(p) != model || taken(p) || std::find(before.begin(), before.end(), p) != before.end()) continue;
      Vector3 q = nat::coords(p);
      float d = sqrtf((q.x - pos.x) * (q.x - pos.x) + (q.y - pos.y) * (q.y - pos.y) + (q.z - pos.z) * (q.z - pos.z));
      if (d < best) {
        best = d;
        *out = p;
      }
    }
    if (out->valid()) {
      keepNew(*out, model, target);
      return true;
    }
  }
  return giveUp(model, "never showed up beside the player", false);
}

// VISE::_CREATE_VEHICLE, then the car found among the vehicles near the
// player by model. Not GET_CLOSEST_VEHICLE: on 1.0.2.1 it faults inside the
// game (null read), and the game fell over soon after.
bool spawnStandInVehicle(uint64_t model, const Vector3 &target, float headingDeg, Entity *out) {
  *out = Entity{};
  if (badModel(model)) return false;
  if (!loadModel(model)) return giveUp(model, "didn't load");
  Vector3 pos = spawnPointNearPlayer();
  ULONGLONG until = GetTickCount64() + 3000;
  float heading = game::rotToGame(0.f, 0.f, headingDeg).z;
  // The cars already here, of whatever model: never one of those. The player's own
  // parked car was taken for the stand-in of itself, and the game removed it as
  // soon as the player was moved on to the next clip: the clip had no car.
  std::vector<Entity> before;
  for (;;) {
    before = nat::nearbyVehicles(game::playerPed(), 128);
    int r = vh::invoke<int>(nat::kViseCreateVehicle, model, pos, heading);
    if (r == 1) break;
    if (r < 0 || GetTickCount64() > until) return false;
    idle();
  }
  until = GetTickCount64() + 5000;
  while (GetTickCount64() < until) {
    idle();
    float best = 8.0f;
    for (const Entity &v : nat::nearbyVehicles(game::playerPed(), 128)) {
      if (nat::model(v) != model || v == g_playerVehicle || taken(v) || std::find(before.begin(), before.end(), v) != before.end())
        continue;
      Vector3 q = nat::coords(v);
      float d = sqrtf((q.x - pos.x) * (q.x - pos.x) + (q.y - pos.y) * (q.y - pos.y) + (q.z - pos.z) * (q.z - pos.z));
      if (d < best) {
        best = d;
        *out = v;
      }
    }
    if (out->valid()) {
      keepNew(*out, model, target);
      return true;
    }
  }
  return giveUp(model, "never showed up beside the player", false);
}

void makeActor(Entity e, bool isPed, bool claim = true) {
  // A borrowed companion stays the story's: claiming it could break the mission that owns it.
  if (claim) nat::missionEntity(e);
  nat::invincible(e, true);
  nat::collision(e, false);
  nat::gravity(e, false);
  // Its toggle is "collision on" (as in GTA V): FALSE takes it away. With
  // TRUE here the actors still collided, and a recorded car driving through
  // live traffic lifted a van onto another car.
  ENTITY::SET_ENTITY_COMPLETELY_DISABLE_COLLISION(e, FALSE, TRUE);
  if (isPed) {
    nat::blockEvents(e, true);
    nat::ragdoll(e, false);
    nat::clearTasks(e);
  }
}

void physicsBack(Entity e) {
  ENTITY::SET_ENTITY_COMPLETELY_DISABLE_COLLISION(e, TRUE, TRUE); // collision back on
  nat::collision(e, true);
  nat::gravity(e, true);
  nat::freeze(e, false);
  nat::invincible(e, false);
  nat::visible(e, true);
}

// Did the recorded player ride in this recorded vehicle?
bool playerRode(const Clip &clip, const ClipEntity &ce) {
  for (uint32_t f = ce.firstFrame; f <= ce.lastFrame && f < clip.frames.size(); ++f)
    for (const Sample &sm : clip.frames[f].samples)
      if ((sm.flags & kSampleInVehicle) && sm.vehicle == ce.id && sm.entity < clip.entities.size() &&
          clip.entities[sm.entity].kind == uint8_t(EntityKind::Player))
        return true;
  return false;
}

// Does the car the recorded player drove get damaged? The player's real car can't
// play it then: nothing is broken on that one.
bool ownCarDamaged(const Clip &clip) {
  for (const ClipEntity &ce : clip.entities) {
    if (EntityKind(ce.kind) != EntityKind::Vehicle || !playerRode(clip, ce)) continue;
    bool first = true;
    uint32_t before = 0;
    for (const ClipEvent &e : clip.events) {
      if (e.kind != kEvVehicle || e.entity != ce.id) continue;
      const uint32_t bits = evBits(e, 4) & 0x00FFFFFFu;
      if (first) before = bits;
      first = false;
      if (bits & ~before) return true;
    }
  }
  return false;
}
bool g_ownCarPlays = true; // the player's real car may play the recorded one

int g_budget = 0; // stand-ins this clip may still spawn
int g_left = 0;   // and all the project's clips together

// The outfits put on stand-ins stay loaded until the project closes. Given back
// right after dressing, as before, the game was free to unload the clothes, and
// people stood (or lay) there naked.
struct Worn {
  Entity ped;
  uint32_t coll = 0xFFFF;
  Entity modelReq, req;
  size_t pieces = 0;
};
std::vector<Worn> g_worn;
bool g_endless = false;     // the player's clip was made endless for recorded shots
int g_wantedBefore = 0;

// A stand-in of an earlier clip that can play this one too: the same model with
// the same parts or clothes. Clips recorded one after another on the same street
// have most of their parked cars in common, and only one clip shows at a time.
bool sameLook(const Clip &a, uint32_t ia, const Clip &b, uint32_t ib, bool car) {
  if (a.entities[ia].model != b.entities[ib].model) return false;
  if (car) {
    std::vector<uint32_t> x = ia < a.mods.size() ? a.mods[ia] : std::vector<uint32_t>{};
    std::vector<uint32_t> y = ib < b.mods.size() ? b.mods[ib] : std::vector<uint32_t>{};
    std::sort(x.begin(), x.end());
    std::sort(y.begin(), y.end());
    return x == y;
  }
  static const PedLook none;
  const PedLook &x = ia < a.looks.size() ? a.looks[ia] : none, &y = ib < b.looks.size() ? b.looks[ib] : none;
  return x.outfit == y.outfit && x.items == y.items;
}
std::vector<Entity> reusable(const Stage &st) {
  const Clip &clip = *st.clip;
  std::vector<Entity> out(clip.entities.size()), used;
  for (const ClipEntity &ce : clip.entities) {
    if (EntityKind(ce.kind) == EntityKind::Player) continue;
    const bool car = EntityKind(ce.kind) == EntityKind::Vehicle;
    for (const Stage &o : g_stages) {
      if (&o == &st || !o.clip || out[ce.id].valid()) continue;
      for (const Actor &a : o.actors)
        if (a.spawned && (a.kind == EntityKind::Vehicle) == car && std::find(used.begin(), used.end(), a.handle) == used.end() &&
            sameLook(*o.clip, a.id, clip, ce.id, car) && nat::exists(a.handle)) {
          out[ce.id] = a.handle;
          used.push_back(a.handle);
          break;
        }
    }
  }
  return out;
}

// People who walked about without any movement recorded (clips from before 0.1.3
// lose them once 32 people are in sight). They would slide around like dummies.
// A clip with nobody's movement at all is left as it is.
std::vector<bool> slidersOf(const Clip &clip, bool forGood = false) { // forGood: leave out those who also ride
  std::vector<bool> out(clip.entities.size(), false);
  bool any = false; // in a car at some time: kept, or it would have no driver
  std::vector<bool> rides(out.size(), false);
  for (const ClipEntity &ce : clip.entities) any |= ce.poseBones != 0;
  if (!any) return out;
  for (const ClipFrame &f : clip.frames)
    for (const Sample &s : f.samples)
      if (s.entity < out.size() && EntityKind(clip.entities[s.entity].kind) == EntityKind::Ped && !clip.entities[s.entity].poseBones &&
          !(s.flags & kSampleInVehicle) && s.vel[0] * s.vel[0] + s.vel[1] * s.vel[1] > 0.25f)
        out[s.entity] = true;
      else if (s.entity < out.size() && (s.flags & kSampleInVehicle))
        rides[s.entity] = true;
  if (forGood)
    for (size_t i = 0; i < out.size(); ++i)
      if (rides[i]) out[i] = false;
  return out;
}

// Which recorded peds and vehicles get a stand-in. Every spawn costs a slot
// in the game's entity pools, and a clip can hold hundreds of passers-by (the
// recorder keeps all it saw), so only those that came closest to the
// recorded player are staged: StandInPeds / StandInAnimals / StandInVehicles per clip, and
// StandInTotal for the whole project.
std::vector<bool> chooseStandIns(const Clip &clip, const std::vector<Entity> &reuse) {
  size_t n = clip.entities.size();
  std::vector<float> closest(n, 1e9f);
  uint32_t playerId = 0xFFFFFFFF;
  for (const ClipEntity &ce : clip.entities)
    if (EntityKind(ce.kind) == EntityKind::Player) playerId = ce.id;
  for (size_t f = 0; f < clip.frames.size(); f += 5) { // every 5th sample is plenty
    const Sample *ps = playerId != 0xFFFFFFFF ? find(clip.frames[f], playerId) : nullptr;
    for (const Sample &sm : clip.frames[f].samples) {
      if (sm.entity >= n) continue;
      float d = 0.f;
      if (ps) {
        float dx = sm.pos[0] - ps->pos[0], dy = sm.pos[1] - ps->pos[1], dz = sm.pos[2] - ps->pos[2];
        d = sqrtf(dx * dx + dy * dy + dz * dz);
      }
      closest[sm.entity] = std::min(closest[sm.entity], d);
    }
  }
  int maxPeds = paths::iniInt("StandInPeds", 24), maxVeh = paths::iniInt("StandInVehicles", 32),
      maxBeasts = paths::iniInt("StandInAnimals", 12);
  std::vector<size_t> peds, vehs, beasts;
  for (size_t i = 0; i < n; ++i) {
    EntityKind k = EntityKind(clip.entities[i].kind);
    if (animals::isAnimal(clip.entities[i])) beasts.push_back(i); // places of their own: birds pushed people out
    else if (k == EntityKind::Ped) peds.push_back(i);
    else if (k == EntityKind::Vehicle) vehs.push_back(i);
  }
  // No stand-ins spent on people who won't be shown.
  const std::vector<bool> slides = slidersOf(clip, true);
  for (std::vector<size_t> *list : {&peds, &beasts})
    list->erase(std::remove_if(list->begin(), list->end(), [&](size_t i) { return slides[i]; }), list->end());
  // Drivers go with their cars, or those would drive themselves.
  for (size_t f = 0; f < clip.frames.size(); f += 5)
    for (const Sample &sm : clip.frames[f].samples)
      if (sm.entity < n && EntityKind(clip.entities[sm.entity].kind) == EntityKind::Ped && (sm.flags & kSampleInVehicle) &&
          sm.seat == -1 && sm.vehicle < n)
        closest[sm.entity] = std::min(closest[sm.entity], closest[sm.vehicle] * 0.5f);
  auto byDist = [&](size_t a, size_t b) { return closest[a] < closest[b]; };
  std::sort(peds.begin(), peds.end(), byDist);
  std::sort(vehs.begin(), vehs.end(), byDist);
  std::sort(beasts.begin(), beasts.end(), byDist);
  std::vector<bool> chosen(n, false);
  // Vehicles the recorded player rode in come first.
  for (size_t i : vehs)
    if (playerRode(clip, clip.entities[i])) { chosen[i] = true; --maxVeh; --g_budget; }
  // Those already standing about for an earlier clip cost nothing.
  for (size_t i = 0; i < n; ++i)
    if (reuse[i].valid() && !chosen[i]) {
      chosen[i] = true;
      --(EntityKind(clip.entities[i].kind) == EntityKind::Vehicle ? maxVeh : animals::isAnimal(clip.entities[i]) ? maxBeasts : maxPeds);
    }
  size_t pi = 0, vi = 0, bi = 0;
  for (int round = 1; g_budget > 0 && ((pi < peds.size() && maxPeds > 0) || (vi < vehs.size() && maxVeh > 0) || (bi < beasts.size() && maxBeasts > 0)); ++round) {
    // Alternate so no kind takes the whole budget; an animal every third time.
    while (pi < peds.size() && chosen[peds[pi]]) ++pi;
    if (pi < peds.size() && maxPeds > 0) { chosen[peds[pi++]] = true; --maxPeds; --g_budget; }
    while (vi < vehs.size() && chosen[vehs[vi]]) ++vi;
    if (g_budget > 0 && vi < vehs.size() && maxVeh > 0) { chosen[vehs[vi++]] = true; --maxVeh; --g_budget; }
    if (round % 3) continue;
    while (bi < beasts.size() && chosen[beasts[bi]]) ++bi;
    if (g_budget > 0 && bi < beasts.size() && maxBeasts > 0) { chosen[beasts[bi++]] = true; --maxBeasts; --g_budget; }
  }
  return chosen;
}

// The recorded car's paint, livery and parts: take off what the stand-in
// came with that the recorded car did not have, and fit the recorded items
// (an item replaces the one in its slot). Fitting comes first, and the
// stand-in's own parts only go once every recorded one is on: a car whose
// recorded body didn't take was left as four wheels and a seat. Returns how
// many recorded items are still missing; checkParts tries those again.
int fitRecordedParts(Entity veh, const std::vector<uint32_t> &items) {
  if (items.empty()) return 0;
  std::vector<uint32_t> want = items;
  std::sort(want.begin(), want.end());
  want.erase(std::unique(want.begin(), want.end()), want.end());
  for (uint32_t item : items) nat::preloadModItem(item);
  std::vector<uint32_t> before = nat::modItems(veh);
  std::sort(before.begin(), before.end());
  for (uint32_t item : items)
    if (!std::binary_search(before.begin(), before.end(), item)) nat::addModItem(veh, item);
  std::vector<uint32_t> now = nat::modItems(veh);
  std::sort(now.begin(), now.end());
  int missing = 0;
  for (uint32_t item : want) missing += !std::binary_search(now.begin(), now.end(), item);
  if (missing) return missing;
  int removed = 0;
  for (uint32_t have : nat::modItems(veh))
    if (!std::binary_search(want.begin(), want.end(), have)) {
      nat::removeModItem(veh, have);
      ++removed;
    }
  static int s_logged = 0;
  if (s_logged < 4) {
    ++s_logged;
    game::log("replay: stand-in car given %zu recorded parts (%d of its own taken off)", items.size(), removed);
  }
  return 0;
}

// Some seconds after the cars were spawned, with their parts' files loaded:
// fit again whatever didn't take, and say in the log which cars still lack parts.
void checkParts(const Clip &clip, Stage &st) {
  std::vector<const Actor *> left;
  int cars = 0;
  for (const Actor &a : st.actors)
    if (a.spawned && !a.shared && a.kind == EntityKind::Vehicle && a.id < clip.mods.size() && !clip.mods[a.id].empty()) {
      ++cars;
      left.push_back(&a);
    }
  size_t firstTry = 0;
  for (int pass = 0; pass < 6 && !left.empty(); ++pass) {
    std::vector<const Actor *> again;
    for (const Actor *a : left)
      if (nat::exists(a->handle) && fitRecordedParts(a->handle, clip.mods[a->id])) again.push_back(a);
    if (pass == 0) firstTry = again.size();
    left.swap(again);
    if (!left.empty())
      for (int i = 0; i < 10; ++i) idle();
  }
  game::log("replay: parts checked on %d stand-in cars: %zu needed another go, %zu still lack some", cars, firstTry, left.size());
  for (const Actor *a : left)
    game::log("replay: car %u (model %llX) keeps its own parts: %d of %zu recorded ones don't fit", a->id,
              (unsigned long long)clip.entities[a->id].model, fitRecordedParts(a->handle, clip.mods[a->id]),
              clip.mods[a->id].size());
}

// Dress the stand-in peds as the recorded ones were. All at once, so staging
// waits for the slowest look rather than for each in turn:
//   1. load the model outfit each one wore (a collection only takes loaded clothes)
//   2. a new collection per ped, filled with the recorded pairs, then loaded
//   3. once its look request has loaded, put it on the ped
void dressStandIns(const Clip &clip, Stage &st) {
  struct Dress {
    Entity ped;
    const PedLook *look = nullptr;
    uint64_t model = 0;
    Entity modelReq, req;
    uint32_t coll = 0xFFFF;
    int inserted = 0;
    bool applied = false;
    std::vector<uint64_t> refused;
    int groups = 0; // bone groups before: body, face and one per garment
  };
  std::vector<Dress> q;
  int partial = 0, unknown = 0;
  std::vector<std::unique_ptr<PedLook>> live;
  // An animal's coat is its outfit alone: it never has items. Putting one on an
  // animal hasn't been tried in the game yet, so it is off (a test setting).
  const bool coats = paths::iniInt("TestAnimalCoats", 0) == 1;
  int coated = 0;
  auto coatOnly = [&](uint32_t id) {
    return coats && animals::isAnimal(clip.entities[id]) && clip.looks[id].items.empty() && clip.looks[id].outfit;
  };
  for (const Actor &a : st.actors)
    if (a.spawned && !a.shared && a.kind != EntityKind::Vehicle && a.id < clip.looks.size() &&
        // No items = recorded before its clothes had loaded. The outfit id alone
        // put bare bodies on the street, so such a ped keeps what it spawned in.
        (!clip.looks[a.id].items.empty() || coatOnly(a.id))) {
      Dress d;
      d.ped = a.handle;
      d.look = &clip.looks[a.id];
      d.model = clip.entities[a.id].model;
      if (coatOnly(a.id)) {
        d.groups = pose::meshGroups(a.handle);
        q.push_back(d);
        ++coated;
        continue;
      }
      if (!clip.header.looksHaveClothes()) {
        // Older clips have only the body: put on, it leaves someone naked. A
        // companion who is here now lends their clothes; others keep their own.
        const Borrowable *same = nullptr;
        for (const Borrowable &b : g_borrowable)
          if (b.rider || !clip.looks[a.id].outfit)
            if (nat::exists(b.ped) && nat::model(b.ped) == d.model) same = &b;
        if (!same) {
          ++unknown;
          continue;
        }
        live.push_back(std::make_unique<PedLook>());
        live.back()->outfit = nat::equippedOutfit(same->ped);
        live.back()->items = nat::pedLook(same->ped);
        if (live.back()->items.empty()) continue;
        d.look = live.back().get();
      }
      // Read while its clothes were still loading, a look has little more than a
      // body in it. Someone in the clothes they came with beats someone naked.
      const size_t own = nat::pedLook(a.handle).size(), want = d.look->items.size();
      if (want < 20 && own > want + want / 2) {
        ++partial;
        continue;
      }
      d.groups = pose::meshGroups(a.handle);
      q.push_back(d);
    }
  if (unknown) game::log("replay: %d people keep the clothes they came with (this clip is from before clothes were recorded)", unknown);
  if (partial) game::log("replay: %d people keep the clothes they came with (theirs weren't all recorded)", partial);
  if (q.empty()) return;

  for (Dress &d : q)
    if (d.look->outfit) d.modelReq = nat::requestModelOutfit(d.model, d.look->outfit);
  // Whoever the game took away meanwhile isn't waited for: their clothes never
  // went on, and every clip took the longest wait there is. Frames alone don't
  // count it either: at 15 a second, 180 of them are 12 seconds.
  ULONGLONG since = GetTickCount64();
  auto enough = [&](int frames, ULONGLONG ms) { return frames >= 30 && GetTickCount64() - since > ms; };
  for (int i = 0; i < 120 && !enough(i, 2000); ++i) {
    bool all = true;
    for (Dress &d : q)
      if (d.modelReq.valid() && nat::exists(d.ped) && !nat::outfitRequestLoaded(d.modelReq)) all = false;
    if (all) break;
    idle();
  }

  int itemsAll = 0, itemsTaken = 0;
  for (Dress &d : q) {
    if (d.look->items.empty()) { // only the outfit was read: put the model outfit itself on
      if (d.modelReq.valid() && nat::outfitRequestLoaded(d.modelReq) && nat::exists(d.ped))
        d.applied = nat::applyLookToPed(d.ped, d.modelReq);
      if (coated) {
        const uint32_t now = nat::exists(d.ped) ? nat::equippedOutfit(d.ped) : 0;
        const char *what = animals::nameOf(d.model);
        game::log("test: coat %08X on a %s (%016llX): request %s, %s; it wears %08X now", d.look->outfit, what ? what : "ped",
                  (unsigned long long)d.model, d.modelReq.valid() ? "made" : "refused", d.applied ? "put on" : "not put on", now);
      }
      continue;
    }
    d.coll = nat::newOutfitCollection();
    if (!nat::collectionValid(d.coll)) continue;
    for (uint64_t pair : d.look->items) {
      ++itemsAll;
      if (nat::insertOutfitItem(d.coll, pair)) ++d.inserted;
      else d.refused.push_back(pair);
    }
  }
  // Refused: clothes the game hasn't loaded (yet).
  since = GetTickCount64();
  for (int i = 0; i < 60 && !enough(i, 1000); ++i) {
    bool waiting = false;
    for (Dress &d : q) {
      if (!nat::exists(d.ped)) continue;
      std::vector<uint64_t> still;
      for (uint64_t pair : d.refused)
        if (nat::insertOutfitItem(d.coll, pair)) ++d.inserted;
        else still.push_back(pair);
      d.refused.swap(still);
      waiting |= !d.refused.empty();
    }
    if (!waiting) break;
    idle();
  }
  int kept = 0;
  for (Dress &d : q) {
    if (!d.inserted) continue;
    itemsTaken += d.inserted;
    if (!d.refused.empty()) { // most of the clothes missing: their own are better than none
      std::vector<uint64_t> body = nat::pedLook(d.ped, true);
      size_t clothes = 0;
      for (uint64_t pair : d.look->items) clothes += std::find(body.begin(), body.end(), pair) == body.end();
      if (d.refused.size() * 3 > clothes) {
        d.inserted = 0;
        ++kept;
        continue;
      }
    }
    if (!d.inserted || !nat::loadOutfitCollection(d.coll)) d.inserted = 0;
  }
  idle();
  since = GetTickCount64();
  for (int i = 0; i < 180 && !enough(i, 3000); ++i) {
    bool all = true;
    for (Dress &d : q) {
      if (!d.inserted || d.applied || !nat::exists(d.ped)) continue;
      if (!d.req.valid()) d.req = nat::collectionLookRequest(d.coll);
      if (d.req.valid() && nat::outfitRequestLoaded(d.req)) {
        d.applied = nat::applyLookToPed(d.ped, d.req);
        if (!d.applied) d.inserted = 0; // refused: do not wait on it
      } else {
        all = false;
      }
    }
    if (all) break;
    idle();
  }

  int dressed = 0, gone = 0;
  for (Dress &d : q) {
    dressed += d.applied;
    gone += !nat::exists(d.ped);
    Worn w; // held until unstage (releaseWorn)
    w.ped = d.ped;
    w.coll = d.coll;
    w.modelReq = d.modelReq;
    if (d.applied && d.req.valid()) w.req = d.req;
    w.pieces = d.look->items.size();
    g_worn.push_back(w);
  }
  game::log("replay: dressed %d of %zu stand-in peds as recorded (%d of %d clothing items taken; %d of them gone by now)", dressed, q.size(),
            itemsTaken, itemsAll, gone);
  if (kept) game::log("replay: %d people keep the clothes they came with (the game hasn't loaded the recorded ones)", kept);
  // What is really on them: the item list says yes either way.
  for (int i = 0; dressed && i < 15; ++i) idle();
  int bare = 0;
  std::string text;
  for (const Dress &d : q) {
    if (!d.applied || !nat::exists(d.ped)) continue;
    const int now = pose::meshGroups(d.ped);
    bare += d.groups > 3 && now <= 2;
    char one[32];
    snprintf(one, sizeof(one), " %d>%d", d.groups, now);
    if (text.size() < 160) text += one;
  }
  game::log("replay: bone groups before>after dressing:%s; %d left bare", text.c_str(), bare);
}

void releaseWorn() {
  for (Worn &w : g_worn) {
    if (nat::collectionValid(w.coll)) nat::releaseOutfitCollection(w.coll);
    if (w.modelReq.valid()) nat::releaseOutfitRequest(w.modelReq);
  }
  g_worn.clear();
}

// A clip comes on: everyone's clothes once more. They waited out of sight, some
// of them far away, and may have been undressed there.
void dressAgain(Stage &st) {
  const bool all = !st.dressed; // later only who lost some: it can blink
  st.dressed = true;
  int again = 0, bare = 0;
  for (const Worn &w : g_worn) {
    if (!w.req.valid() || !nat::exists(w.ped)) continue;
    bool here = false;
    for (const Actor &a : st.actors) here |= a.handle == w.ped;
    if (!here || !nat::outfitRequestLoaded(w.req)) continue;
    const bool lost = nat::pedLook(w.ped).size() + 2 < w.pieces;
    bare += lost;
    if (!all && !lost) continue;
    again += nat::applyLookToPed(w.ped, w.req);
  }
  if (again) game::log("replay: clothes put on again for %d people (%d had lost some)", again, bare);
}

// Smoke from wheels that spin faster than the car rolls: burnouts, wheelspin.
// The game was asked to do burnouts itself (its physics, brake and throttle held
// together) and in spam.mp4 did nothing: still wheels, no smoke. So the wheels
// turn as recorded, and this is the effect its own wheels use on hard ground
// (data/effects/vfxwheelinfo).
void noSmoke(Actor &a) {
  for (Actor::Smoke &s : a.smoke) {
    if (s.fx) nat::fxStop(s.fx); // what is in the air drifts off
    const float heat = s.heat, at = s.at; // paused in a burnout: it goes on as hot
    s = Actor::Smoke();
    s.heat = heat;
    s.at = at;
  }
}

// Finds where the tyres meet the road, once, from the car as it stands.
bool findTouch(Actor &a) {
  static const char *const kBones[4] = {"wheel_lf", "wheel_rf", "wheel_lr", "wheel_rr"};
  if (a.touchKnown) return true;
  const float r = wheels::radius(a.handle);
  if (r <= 0.f) return false;
  const Vector3 o = game::localToWorld(a.handle, game::vec(0, 0, 0));
  Vector3 e[3];
  for (int k = 0; k < 3; ++k)
    e[k] = game::localToWorld(a.handle, game::vec(k == 0 ? 1.f : 0.f, k == 1 ? 1.f : 0.f, k == 2 ? 1.f : 0.f));
  for (int i = 0; i < 4; ++i) {
    const int bone = nat::boneNamed(a.handle, nat::joaat(kBones[i]));
    if (bone < 0) return false; // a bike, a boat
    const Vector3 at = nat::bonePosition(a.handle, bone);
    float *l = a.touch[i];
    for (int k = 0; k < 3; ++k)
      l[k] = (e[k].x - o.x) * (at.x - o.x) + (e[k].y - o.y) * (at.y - o.y) + (e[k].z - o.z) * (at.z - o.z);
    if (!(fabsf(l[0]) < 3.f && fabsf(l[1]) < 8.f && fabsf(l[2]) < 3.f)) return false; // not on this car
    l[2] -= r;
  }
  return a.touchKnown = true;
}

// Takes the marks off the road again.
void wipeMarks(Actor &a) {
  if (a.layer.laid) {
    Vector3 lo = game::vec(1e9f, 1e9f, 1e9f), hi = game::vec(-1e9f, -1e9f, -1e9f);
    auto flush = [&] {
      const Vector3 mid = game::vec((lo.x + hi.x) / 2, (lo.y + hi.y) / 2, (lo.z + hi.z) / 2);
      const float dx = hi.x - lo.x, dy = hi.y - lo.y, dz = hi.z - lo.z;
      nat::decalsRemove(mid, 1.f + 0.5f * sqrtf(dx * dx + dy * dy + dz * dz));
      lo = game::vec(1e9f, 1e9f, 1e9f);
      hi = game::vec(-1e9f, -1e9f, -1e9f);
    };
    for (size_t i = 0; i < a.layer.laid && i < a.marks.size(); ++i) {
      for (const float *p : {a.marks[i].a, a.marks[i].b}) {
        lo = game::vec(fminf(lo.x, p[0]), fminf(lo.y, p[1]), fminf(lo.z, p[2]));
        hi = game::vec(fmaxf(hi.x, p[0]), fmaxf(hi.y, p[1]), fmaxf(hi.z, p[2]));
      }
      if (hi.x - lo.x > 20.f || hi.y - lo.y > 20.f) flush(); // along the way it went, not the whole block
    }
    if (hi.x >= lo.x) flush();
  }
  a.layer = tyremarks::Layer();
}

// The rubber on the road by t. The game's own wheel mark, drawn as its scripts
// do: a trail of two points for each piece.
void layMarks(Actor &a, const Clip &clip, float t) {
  static const int s_width = paths::iniInt("TyreMarkWidth", 24); // cm; 0 = none
  if (s_width <= 0 || a.wheel.empty()) return;
  if (!a.marksKnown) {
    if (!findTouch(a)) return;
    a.marksKnown = true;
    const float r = wheels::radius(a.handle);
    for (int i = 0; i < 4; ++i)
      tyremarks::wheel(clip, a.id, a.touch[i], r, i < 2,
                       [&](float at, float &spin) {
                         auto it = std::upper_bound(a.wheel.begin(), a.wheel.end(), at,
                                                    [](float v, const Actor::Wheels &w) { return v < w.t; });
                         const Actor::Wheels &y = it == a.wheel.end() ? a.wheel.back() : *it;
                         const Actor::Wheels &x = it == a.wheel.begin() ? y : *(it - 1);
                         if (fabsf(x.t - at) > 0.3f && fabsf(y.t - at) > 0.3f) return false;
                         const float k = y.t > x.t ? fminf(1.f, fmaxf(0.f, (at - x.t) / (y.t - x.t))) : 0.f;
                         spin = lerp(x.spin[i], y.spin[i], k);
                         return true;
                       },
                       a.marks);
    tyremarks::sort(a.marks);
    if (!a.marks.empty()) {
      const tyremarks::Mark &m = a.marks.front();
      game::log("replay: car %u leaves %zu tyre marks from %.1f s, the first at %.1f %.1f %.2f; tyres at %.2f %.2f %.2f and %.2f %.2f %.2f",
                a.id, a.marks.size(), m.t, m.a[0], m.a[1], m.a[2], a.touch[0][0], a.touch[0][1], a.touch[0][2], a.touch[3][0],
                a.touch[3][1], a.touch[3][2]);
    }
  }
  if (a.marks.empty()) return;
  const ULONGLONG now = GetTickCount64();
  const float dt = a.layerAt ? float(now - a.layerAt) / 1000.f : 0.f;
  a.layerAt = now;
  const size_t laid = a.layer.laid;
  const tyremarks::Layer::Step s = a.layer.step(a.marks, t, dt, 12); // the game queues 32 points a frame
  if (s.wipe) {
    const tyremarks::Layer after = a.layer;
    a.layer.laid = laid;
    wipeMarks(a);
    a.layer = after;
    return;
  }
  for (size_t i = s.first; i < s.last; ++i) {
    const tyremarks::Mark &m = a.marks[i];
    nat::skidStart(float(s_width) / 100.f);
    nat::skidPoint(game::vec(m.a[0], m.a[1], m.a[2]), m.strength);
    nat::skidPoint(game::vec(m.b[0], m.b[1], m.b[2]), m.strength);
    nat::skidEnd();
  }
}

void smokeWheels(Actor &a, const float *spin, float ground, float t, bool playing) {
  static const bool s_on = paths::iniInt("TyreSmoke", 1) == 1;
  if (!s_on || !playing) return noSmoke(a);
  const uint32_t core = nat::joaat("core");
  if (!nat::fxLoaded(core)) { // asked for ahead of the first spin
    static int s_waits = 0;
    if (++s_waits == 300) game::log("replay: the game hasn't loaded its smoke effects after 300 tries");
    return nat::fxRequest(core);
  }
  const float r = wheels::radius(a.handle), tire = wheels::width(a.handle);
  for (int i = 0; i < 4; ++i) {
    Actor::Smoke &s = a.smoke[i];
    const float slip = r > 0.f ? fabsf(spin[i]) * r - ground : 0.f; // m/s of tyre over the road
    // Hard ground where we can't tell; on dirt, sand and grass the game has none.
    const uint32_t name = a.dust[i].known ? a.dust[i].rule.burn : nat::joaat("wheel_burnout_hard");
    if (slip < (s.fx ? 2.5f : 4.f) || !name || (s.fx && s.name != name)) { // as for the tyre marks
      if (s.fx) nat::fxStop(s.fx);
      s.fx = 0;
      continue;
    }
    if (s.fx && !nat::fxExists(s.fx)) s.fx = 0;
    if (!s.fx) {
      if (s.tries >= 5 || GetTickCount64() < s.next) continue;
      ++s.tries;
      s.next = GetTickCount64() + 500;
      if (!findTouch(a)) continue;
      const float l[3] = {a.touch[i][0], a.touch[i][1], a.touch[i][2] + r}; // the wheel's middle
      s.name = name;
      s.fx = nat::fxOnEntity(core, name, a.handle, game::vec(l[0], l[1], l[2]),
                             game::rotToGame(0.f, 0.f, 180.f), smoke::size(r));
      s.heat = smoke::begin(s.heat, s.at >= 0.f ? t - s.at : -1.f, t);
      s.at = -1.f;
      static int s_logged = 0;
      if (s_logged++ < 40)
        game::log("replay: car %u wheel %d slips %.1f m/s, smoke %d at %.2f %.2f %.2f, tire %.2f m wide, radius %.2f", a.id, i, slip, s.fx, l[0],
                  l[1], l[2], wheels::width(a.handle), r);
    }
    if (s.fx) {
      s.tries = 0;
      if (s.at >= 0.f && t > s.at && t - s.at < 0.5f) s.heat = smoke::heat(s.heat, slip, t - s.at);
      s.at = t;
      const smoke::Inputs in = smoke::inputs(s.heat, slip, ground, tire, smoke::size(r));
      nat::fxEvolve(s.fx, nat::joaat("width"), in.width);
      nat::fxEvolve(s.fx, nat::joaat("temp"), in.temp);
      nat::fxEvolve(s.fx, nat::joaat("temp2"), in.temp2);
      nat::fxEvolve(s.fx, nat::joaat("temp3"), in.temp3);
      nat::fxEvolve(s.fx, nat::joaat("slip"), in.slip);
      nat::fxEvolve(s.fx, nat::joaat("speed"), in.speed);
    }
  }
}

int g_dusts = 0; // effects of this kind in the world

void stopDust(Actor::Dust::Fx &d) {
  if (d.fx) {
    nat::fxStop(d.fx); // what is in the air settles
    --g_dusts;
  }
  d.fx = 0;
}
void noDust(Actor &a) {
  for (Actor::Dust &d : a.dust) {
    for (Actor::Dust::Fx &f : d.fx) {
      stopDust(f);
      f = Actor::Dust::Fx();
    }
    d.known = d.looked = false;
  }
}

// The middle of each wheel, once. Bikes have two.
void findSpots(Actor &a) {
  static const char *const kBones[4] = {"wheel_lf", "wheel_rf", "wheel_lr", "wheel_rr"};
  a.spots = 0;
  bool has[4] = {};
  for (int i = 0; i < 4; ++i) {
    const int bone = nat::boneNamed(a.handle, nat::joaat(kBones[i]));
    if (bone < 0) continue;
    const Vector3 l = game::worldToLocal(a.handle, nat::bonePosition(a.handle, bone));
    has[i] = fabsf(l.x) < 3.f && fabsf(l.y) < 8.f && fabsf(l.z) < 3.f && fabsf(l.y) > 0.1f;
    a.spot[i][0] = l.x;
    a.spot[i][1] = l.y;
    a.spot[i][2] = l.z;
  }
  if (has[0] && has[1] && has[2] && has[3]) a.spots = 4;
  else if (has[0] && has[2] && !has[1] && !has[3]) {
    a.spots = 2;
    for (int k = 0; k < 3; ++k) a.spot[1][k] = a.spot[2][k];
  }
}

// Keeps one effect going at a wheel's foot while it is wanted, as the game does.
// Null: not running.
Actor::Dust::Fx *dustFx(Actor &a, Actor::Dust::Fx &f, uint32_t name, bool wanted, const Vector3 &foot, float toward, float size) {
  if (f.fx && !nat::fxExists(f.fx)) {
    f.fx = 0;
    --g_dusts;
  }
  if (f.fx && (!wanted || f.name != name)) stopDust(f);
  if (!wanted || !name) return nullptr;
  if (f.name != name) f.tries = 0, f.next = 0;
  if (!f.fx) {
    if (f.tries >= 5 || GetTickCount64() < f.next || g_dusts >= 96) return nullptr;
    ++f.tries;
    f.next = GetTickCount64() + 500;
    f.name = name;
    f.fx = nat::fxOnEntity(nat::joaat("core"), name, a.handle, foot, game::rotToGame(0.f, 0.f, toward), size);
    static int s_logged = 0;
    if (s_logged++ < 40)
      game::log("replay: car %u throws up %08X, effect %d at %.2f %.2f %.2f facing %.0f", a.id, name, f.fx, foot.x, foot.y, foot.z, toward);
    if (!f.fx) return nullptr;
    ++g_dusts;
  }
  f.tries = 0;
  nat::fxOffsets(f.fx, foot, game::rotToGame(0.f, 0.f, toward));
  return &f;
}

// Dust, dirt, sand, grass and spray, as the game's own wheels throw them up.
// Placed cars don't touch the road, so theirs make none. p, rot: the car's place
// (rot in degrees); v: m/s; spin: each wheel's rad/s, null = none recorded.
void dustWheels(Actor &a, const Vector3 &p, const float rot[3], const Vector3 &v, const float *spin, bool playing) {
  static const bool s_on = paths::iniInt("WheelDust", 1) == 1;
  if (!s_on || !playing) return noDust(a);
  if (a.spots < 0) findSpots(a);
  if (!a.spots) return;
  const float r = wheels::radius(a.handle);
  const Vector3 cam = nat::renderedCamCoord();
  const float dx = p.x - cam.x, dy = p.y - cam.y, dz = p.z - cam.z, away = sqrtf(dx * dx + dy * dy + dz * dz);
  if (r <= 0.f || away > 600.f) return noDust(a);
  const uint32_t core = nat::joaat("core");
  if (!nat::fxLoaded(core)) return nat::fxRequest(core);
  const tyremarks::Axes ax = tyremarks::axesOf(rot);
  const float right = v.x * ax.x[0] + v.y * ax.x[1] + v.z * ax.x[2], ahead = v.x * ax.y[0] + v.y * ax.y[1] + v.z * ax.y[2];
  const float ground = sqrtf(right * right + ahead * ahead), size = smoke::size(r);
  const bool bike = a.spots == 2, rain = ground::wet();
  const float width = smoke::inputs(0.f, 0.f, 0.f, wheels::width(a.handle), size).width;
  for (int i = 0; i < a.spots; ++i) {
    Actor::Dust &d = a.dust[i];
    const float *l = a.spot[i];
    float w[3];
    const float at[3] = {p.x, p.y, p.z};
    for (int k = 0; k < 3; ++k) w[k] = at[k] + ax.x[k] * l[0] + ax.y[k] * l[1] + ax.z[k] * l[2];
    const float gone = fabsf(w[0] - d.at[0]) + fabsf(w[1] - d.at[1]) + fabsf(w[2] - d.at[2]);
    if (!d.looked || gone > 0.7f) {
      uint32_t material = 0;
      d.looked = true;
      for (int k = 0; k < 3; ++k) d.at[k] = w[k];
      d.known = ground::under(a.handle, game::vec(w[0], w[1], w[2]), d.rule, material);
    }
    const dust::Rule &rule = d.rule;
    const Vector3 foot = game::vec(l[0], l[1], l[2] - r);
    const float high = dust::camAngle(rule, w[0] - cam.x, w[1] - cam.y, w[2] - cam.z);
    const dust::Way way = dust::way(bike, right, ahead);
    if (const Actor::Dust::Fx *f = dustFx(a, d.fx[0], rule.roll, d.known && away < rule.rollRange && dust::on(d.fx[0].fx != 0, ground, rule.rollFrom),
                                          foot, dust::heading(right, ahead), size)) {
      nat::fxEvolve(f->fx, nat::joaat("width"), width);
      nat::fxEvolve(f->fx, nat::joaat("groundspeed"), dust::part(ground, rule.rollFrom, rule.rollFull));
      nat::fxEvolve(f->fx, nat::joaat("wetness"), rain ? 1.f : 0.f);
      nat::fxEvolve(f->fx, 0xAA03196Eu, way.a);
      nat::fxEvolve(f->fx, 0x760E1B35u, way.b);
      nat::fxEvolve(f->fx, nat::joaat("camangle"), high);
    }
    // Where the ground has its own burnout smoke that is what a spinning wheel gives.
    float s[2] = {};
    if (spin) dust::sliding(right, ahead, spin[i], r, s);
    const float slip = spin ? sqrtf(s[0] * s[0] + s[1] * s[1]) : 0.f;
    if (const Actor::Dust::Fx *f = dustFx(a, d.fx[1], rule.slip, d.known && !rule.burn && away < rule.slipRange &&
                                          dust::on(d.fx[1].fx != 0, slip, fmaxf(1.f, rule.slipFrom)), foot, dust::heading(s[0], s[1]), size)) {
      nat::fxEvolve(f->fx, nat::joaat("width"), width);
      nat::fxEvolve(f->fx, nat::joaat("slip"), dust::part(slip, rule.slipFrom, rule.slipFull));
      nat::fxEvolve(f->fx, nat::joaat("wetness"), rain ? 1.f : 0.f);
      nat::fxEvolve(f->fx, nat::joaat("speed"), dust::part(ground, rule.speedFrom, rule.speedFull));
      nat::fxEvolve(f->fx, 0xAA03196Eu, way.a);
      nat::fxEvolve(f->fx, 0x760E1B35u, way.b);
    }
  }
}

void stageOne(Stage &st, void (*progress)(float), float p0, float p1) {
  const Clip &clip = *st.clip;
  Entity player = game::playerPed();
  // Stand the player at the clip's start so the world streams in there and
  // the stand-ins spawn within reach (peds are found around the player).
  Vector3 origin = game::vec(clip.header.origin[0], clip.header.origin[1], clip.header.origin[2]);
  if (nat::inAnyVehicle(player)) {
    nat::warpOut(player);
    idle();
  }
  nat::focusAt(origin);
  nat::setCoords(player, origin);
  // Held there: staging takes many seconds, the ground may not have loaded, and
  // the player fell 150 m through the map (the camera then started down there).
  nat::freeze(player, true);
  g_playerMoved = true;
  for (int i = 0; i < 30; ++i) idle(); // about half a second of streaming

  bool playerUsed = false;
  size_t n = clip.entities.size();
  std::vector<Entity> reuse = reusable(st);
  std::vector<bool> chosen = chooseStandIns(clip, reuse);
  int again = 0;
  for (const ClipEntity &ce : clip.entities) // all at once: they load together
    if (chosen[ce.id] && !reuse[ce.id].valid() && !badModel(ce.model)) askModel(ce.model);
  // Vehicles first: peds may be seated in them.
  for (int pass = 0; pass < 2; ++pass)
    for (size_t i = 0; i < n; ++i) {
      const ClipEntity &ce = clip.entities[i];
      bool isVeh = EntityKind(ce.kind) == EntityKind::Vehicle;
      if ((pass == 0) != isVeh) continue;
      if (progress) progress(p0 + (p1 - p0) * float(size_t(pass) * n + i) / float(2 * n + 1));
      Actor a;
      a.id = ce.id;
      a.kind = EntityKind(ce.kind);

      const Sample *first = nullptr; // where to spawn it
      for (uint32_t f = ce.firstFrame; f < clip.frames.size() && !first; ++f) first = find(clip.frames[f], ce.id);
      if (!first) continue;
      Vector3 at = game::vec(first->pos[0], first->pos[1], first->pos[2]);

      if (a.kind == EntityKind::Player && !playerUsed && nat::model(player) == ce.model) {
        a.handle = player;
        playerUsed = true;
      } else if (a.kind == EntityKind::Vehicle) {
        if (g_ownCarPlays && !g_playerCarUsed && nat::exists(g_playerVehicle) && nat::model(g_playerVehicle) == ce.model &&
            playerRode(clip, ce)) {
          a.handle = g_playerVehicle; // borrowed, as the player's ped is
          g_playerCarUsed = true;
        } else if (reuse[i].valid()) {
          a.handle = reuse[i];
          a.spawned = a.shared = true;
          ++again;
        } else {
          if (!chosen[i] || (GetTickCount64() > g_stageBy && !playerRode(clip, ce)) || !spawnStandInVehicle(ce.model, at, first->rot[2], &a.handle)) continue;
          a.spawned = true;
          if (ce.id < clip.mods.size()) fitRecordedParts(a.handle, clip.mods[ce.id]);
        }
      } else {
        // Companions play themselves; passers-by only when no stand-in can be made
        // (the game removes its own once the player has moved on).
        auto borrow = [&](bool ridersOnly) {
          for (Borrowable &b : g_borrowable) {
            if (b.used || (ridersOnly && !b.rider) || !nat::exists(b.ped) || nat::model(b.ped) != ce.model || taken(b.ped)) continue;
            b.used = true;
            a.handle = b.ped;
            a.borrowed = true;
            if (nat::inAnyVehicle(b.ped)) nat::warpOut(b.ped);
            nat::setCoords(b.ped, at);
            game::log("replay: ped %u played by the real one beside you (model %llX)", ce.id,
                      (unsigned long long)ce.model);
            return;
          }
        };
        borrow(true);
        if (!a.borrowed && !chosen[i]) continue;
        if (!a.borrowed && reuse[i].valid()) {
          a.handle = reuse[i];
          a.spawned = a.shared = true;
          ++again;
        }
        if (!a.borrowed && !a.spawned && GetTickCount64() < g_stageBy && spawnStandInPed(ce.model, at, first->rot[2], &a.handle)) a.spawned = true;
        if (!a.borrowed && !a.spawned) borrow(false);
        if (!a.borrowed && !a.spawned) continue;
      }
      if (!a.shared) makeActor(a.handle, a.kind != EntityKind::Vehicle, !a.borrowed);
      if (a.spawned) nat::visible(a.handle, false); // shown when its clip plays
      st.actors.push_back(a);
    }

  dressStandIns(clip, st);
  checkParts(clip, st);
  for (Actor &a : st.actors)
    if (a.kind != EntityKind::Vehicle) a.climbs = climb::find(clip, a.id);
  const std::vector<bool> slides = slidersOf(clip);
  for (Actor &a : st.actors) a.slides = slides[a.id];
  for (Actor &a : st.actors)
    if (a.kind == EntityKind::Vehicle) {
      a.travel = travelOf(clip, a.id);
      a.steer = steerOf(clip, a.id);
      auto parked = [&](uint32_t f, uint32_t f2) { // over two samples: one being removed reads as still
        for (uint32_t i : {f, f2}) {
          const Sample *s = i < clip.frames.size() ? find(clip.frames[i], a.id) : nullptr;
          if (!s || (s->flags & kSampleEngineOn) || fabsf(s->vel[0]) + fabsf(s->vel[1]) + fabsf(s->vel[2]) > 0.1f) return false;
        }
        return true;
      };
      const ClipEntity &ce = clip.entities[a.id];
      a.restFirst = parked(ce.firstFrame, ce.firstFrame + 1);
      a.restLast = ce.lastFrame > 0 && parked(ce.lastFrame, ce.lastFrame - 1);
      // Moving, and holding its course over the next (last) half second: it can be
      // shown some way farther along that line than it was recorded.
      auto straight = [&](uint32_t f, int dir) {
        const Sample *s = f < clip.frames.size() ? find(clip.frames[f], a.id) : nullptr;
        const int64_t g = int64_t(f) + dir * 15;
        const Sample *e = g >= 0 && g < int64_t(clip.frames.size()) ? find(clip.frames[size_t(g)], a.id) : nullptr;
        if (!s || !e || s->vel[0] * s->vel[0] + s->vel[1] * s->vel[1] < 9.f) return false;
        return fabsf(lerpAngle(s->rot[2], e->rot[2], 1.f) - s->rot[2]) < 4.f;
      };
      a.comesIn = ce.firstFrame > 1 && !playerRode(clip, ce) && straight(ce.firstFrame, +1);
      a.goesOut = ce.lastFrame + 2 < clip.frames.size() && !playerRode(clip, ce) && straight(ce.lastFrame, -1);
      float angle[wheels::kMaxWheels] = {};
      for (const ClipEvent &e : clip.events)
        if (e.kind == kEvWheels && e.entity == a.id) {
          Actor::Wheels w;
          w.t = e.t;
          for (int k = 0; k < wheels::kMaxWheels; ++k) {
            w.spin[k] = e.v[k];
            if (!a.wheel.empty()) angle[k] -= 0.5f * (e.v[k] + a.wheel.back().spin[k]) * (e.t - a.wheel.back().t);
            w.angle[k] = angle[k];
          }
          a.wheel.push_back(w);
        } else if (e.kind == kEvSprings && e.entity == a.id) {
          wheels::Springs up;
          for (int k = 0; k < wheels::kMaxWheels; ++k) wheels::unpackSpring(evBits(e, k), up.up[k]);
          a.springs.push_back({e.t, up});
        }
    }

  int nVeh = 0, nPed = 0;
  std::map<std::string, int> nAnimal;
  for (const ClipEntity &ce : clip.entities) {
    char label[32];
    EntityKind k = EntityKind(ce.kind);
    if (k == EntityKind::Player) snprintf(label, sizeof(label), "Player");
    else if (k == EntityKind::Vehicle) snprintf(label, sizeof(label), "Vehicle %d", ++nVeh);
    else if (animals::isAnimal(ce)) {
      const char *what = animals::nameOf(ce.model);
      if (!what) what = "Animal";
      snprintf(label, sizeof(label), "%s %d", what, ++nAnimal[what]);
    } else snprintf(label, sizeof(label), "Ped %d", ++nPed);
    st.labels.push_back(std::make_unique<std::string>(label));
    st.targets.push_back({ce.id, k, st.labels.back()->c_str()});
  }
  game::log("replay: %zu of %zu actors staged for %s (%d shared with an earlier clip)", st.actors.size(), n, clip.name.c_str(), again);
}

// The player and borrowed companions out of any car, before the stand-in car
// they sit in is hidden or deleted: hidden and deleted with someone inside, it
// left the player invisible in the game afterwards.
void leaveCars() {
  Entity player = game::playerPed();
  std::vector<Entity> people;
  if (g_playerMoved && nat::exists(player) && nat::inAnyVehicle(player)) people.push_back(player);
  for (const Borrowable &b : g_borrowable)
    if (b.used && nat::exists(b.ped) && nat::inAnyVehicle(b.ped)) people.push_back(b.ped);
  if (people.empty()) return;
  nat::timeScale(1.0f); // paused, nobody gets out
  for (const Entity &p : people) {
    nat::freeze(p, false); // held in place, they stayed in the seat
    nat::exitVehicleNow(p);
  }
  int waited = 0;
  auto inside = [&] {
    int k = 0;
    for (const Entity &p : people) k += nat::exists(p) && nat::inAnyVehicle(p);
    return k;
  };
  int left = inside();
  for (; left && waited < 30; ++waited) {
    if (waited == 10) // the older way
      for (const Entity &p : people)
        if (nat::inAnyVehicle(p)) nat::warpOut(p);
    if (waited == 20) // placing someone takes them out of the seat
      for (const Entity &p : people)
        if (nat::inAnyVehicle(p)) nat::setCoords(p, nat::coords(p));
    idle();
    left = inside();
  }
  game::log("replay: %zu people out of their cars after %d ticks, %d still inside", people.size(), waited, left);
}

// Actors the game took away while their clip waited (it can be kilometres off):
// made again, or the clip plays without them.
// A few at a time: one by one, each waits several frames for its model and to show up.
void remakeMissing(Stage &st, void (*progress)(float)) {
  if (!st.clip) return;
  const Clip &clip = *st.clip;
  const Entity player = game::playerPed();
  struct Job {
    size_t actor;
    uint64_t model;
    Vector3 to, spot;
    float heading;
    bool car;
    int step = 0; // 0 its model loads, 1 it is asked for, 2 it is looked for, 3 done
    ULONGLONG until = 0;
    std::vector<Entity> before; // those already here are the game's own
  };
  std::vector<Job> jobs;
  int missing = 0;
  for (int pass = 0; pass < 2; ++pass) // cars first: people may sit in them
    for (size_t i = 0; i < st.actors.size(); ++i) {
      const Actor &a = st.actors[i];
      if ((a.kind == EntityKind::Vehicle) != (pass == 0) || a.lost || a.handle == player || nat::exists(a.handle)) continue;
      if (a.id >= clip.entities.size()) continue;
      ++missing;
      const ClipEntity &ce = clip.entities[a.id];
      const Sample *first = nullptr;
      for (uint32_t f = ce.firstFrame; f < clip.frames.size() && !first; ++f) first = find(clip.frames[f], ce.id);
      if (!first) continue;
      Job j;
      j.actor = i;
      j.model = ce.model;
      j.to = game::vec(first->pos[0], first->pos[1], first->pos[2]);
      j.heading = first->rot[2];
      j.car = pass == 0;
      jobs.push_back(std::move(j));
    }
  if (!missing) return;
  const ULONGLONG from = GetTickCount64();
  nat::timeScale(1.0f); // nothing appears while the world is held still
  if (progress) progress(0.f);
  for (const Job &j : jobs)
    if (!badModel(j.model)) askModel(j.model);
  Stage made;
  made.clip = &clip;
  const size_t most = size_t(std::clamp(paths::iniInt("SpawnTogether", 4), 1, 6));
  size_t done = 0, next = 0;
  std::vector<size_t> now;
  auto finish = [&](Job &j, bool ok) {
    j.step = 3;
    ++done;
    if (!ok) st.actors[j.actor].lost = true; // don't wait for it every time the clip is opened
  };
  while (done < jobs.size()) {
    now.erase(std::remove_if(now.begin(), now.end(), [&](size_t i) { return jobs[i].step == 3; }), now.end());
    while (next < jobs.size() && now.size() < (jobs[next].car ? std::min<size_t>(most, 3) : most)) {
      if (!jobs[next].car && !now.empty() && jobs[now.front()].car) break; // the cars first
      if (GetTickCount64() - from > 10000) { // enough waited: the rest the next time this clip comes on
        done += jobs.size() - next;
        next = jobs.size();
        break;
      }
      jobs[next].until = GetTickCount64() + 5000;
      now.push_back(next++);
    }
    for (size_t i : now) {
      Job &j = jobs[i];
      const ULONGLONG t = GetTickCount64();
      if (j.step == 0) {
        if (badModel(j.model)) { finish(j, false); continue; }
        if (!modelLoaded(j.model)) {
          if (t > j.until) finish(j, giveUp(j.model, "didn't load"));
          else askModel(j.model);
          continue;
        }
        j.step = 1;
        j.spot = spawnPointNearPlayer();
        j.until = t + 3000;
      }
      if (j.step == 1) {
        j.before = j.car ? nat::nearbyVehicles(player, 128) : nat::nearbyPeds(player);
        const int r = j.car ? vh::invoke<int>(nat::kViseCreateVehicle, j.model, j.spot, game::rotToGame(0.f, 0.f, j.heading).z)
                            : vh::invoke<int>(nat::kViseCreatePed, j.model, j.spot, j.heading * game::kDeg2Rad);
        if (r == 1) {
          j.step = 2;
          j.until = t + 3000;
        } else if (r < 0 || t > j.until) {
          finish(j, false);
        }
        continue; // it shows up on a later frame
      }
      Entity e;
      float best = j.car ? 8.f : 6.f;
      for (const Entity &o : j.car ? nat::nearbyVehicles(player, 128) : nat::nearbyPeds(player)) {
        if (nat::model(o) != j.model || o == g_playerVehicle || taken(o) || std::find(j.before.begin(), j.before.end(), o) != j.before.end())
          continue;
        const Vector3 q = nat::coords(o);
        const float d = sqrtf((q.x - j.spot.x) * (q.x - j.spot.x) + (q.y - j.spot.y) * (q.y - j.spot.y) + (q.z - j.spot.z) * (q.z - j.spot.z));
        if (d < best) {
          best = d;
          e = o;
        }
      }
      if (!e.valid()) {
        if (t > j.until) finish(j, giveUp(j.model, "never showed up beside the player", false));
        continue;
      }
      keepNew(e, j.model, j.to);
      Actor &a = st.actors[j.actor];
      a.handle = e;
      a.spawned = true;
      a.borrowed = a.shared = false;
      a.engineAt = 0;
      a.engineSet = 0;
      if (j.car && a.id < clip.mods.size()) fitRecordedParts(e, clip.mods[a.id]);
      makeActor(e, !j.car);
      nat::visible(e, false);
      Actor m; // what dressing and the parts check look at
      m.id = a.id;
      m.kind = a.kind;
      m.handle = e;
      m.spawned = true;
      made.actors.push_back(std::move(m));
      finish(j, true);
    }
    if (progress) progress(0.8f * float(done) / float(jobs.size()));
    if (done < jobs.size()) idle();
  }
  const size_t n = made.actors.size();
  const float spawned = float(GetTickCount64() - from) / 1000.f;
  if (n) {
    if (progress) progress(0.85f);
    dressStandIns(clip, made);
    checkParts(clip, made);
  }
  if (progress) progress(1.f);
  game::log("replay: %s had lost %d actors to the game; %zu made again in %.1f s (%.1f s to dress them)", clip.name.c_str(), missing, n,
            float(GetTickCount64() - from) / 1000.f, float(GetTickCount64() - from) / 1000.f - spawned);
}

void deactivate(Stage &st) {
  Entity player = game::playerPed();
  if (&st == cur()) game::log("replay: %s", pose::describe().c_str());
  if (&st == cur() && st.clip && face::playing())
    game::log("replay: %zu recorded faces in this clip%s; %s", st.clip->faces.size(), st.clip->faces.empty() ? " (faces are recorded since 0.1.5-test8)" : "", face::describe().c_str());
  for (Actor &a : st.actors) {
    if (a.poseSlot >= 0) pose::undrive(a.poseSlot);
    a.poseSlot = -1;
    a.inVehicle = false;
    noSmoke(a);
    noDust(a);
    wipeMarks(a);
    if (a.spawned && a.kind == EntityKind::Vehicle && (a.damage & 0x00FFFFFFu) && nat::exists(a.handle))
      nat::vehicleFixed(a.handle); // it may play in the next clip too
    a.damage = 0;
    a.glass = 0;
    if (nat::exists(a.handle)) breakGlass(a); // not solid any more
    if (nat::exists(a.handle) && a.handle != player && a.handle != g_playerVehicle) nat::visible(a.handle, false);
  }
}

void activate(Stage &st) {
  Entity player = game::playerPed();
  // The player may sit in the last clip's car: out, before this clip places them.
  if (nat::inAnyVehicle(player)) nat::warpOut(player);
  for (Actor &a : st.actors) {
    a.inVehicle = false;
    a.lightsSet = false; // set afresh from this clip
    a.stateSet = false;
    a.weapon = 0;
    a.weaponAt = 0;
    a.shown = false;
    if (a.kind != EntityKind::Vehicle && a.id < st.clip->entities.size() && st.clip->entities[a.id].poseBones &&
        nat::exists(a.handle)) {
      uint64_t state = pose::stateOf(a.handle);
      a.poseSlot = state ? pose::drive(state) : -1;
      a.poseState = state;
      a.poseCheck = 0;
    }
  }
  dressAgain(st);
}

// What this ped holds at t. Changing weapons passes through empty hands for a
// moment; equipped at once each time, the guns popped in and out of the hands.
uint32_t weaponAt(const Clip &clip, uint16_t id, float t) {
  const ClipEvent *e = clip.eventAt(kEvWeapon, id, t);
  if (!e) return 0;
  uint32_t w = evBits(*e, 0);
  if (w == kUnarmed || !w)
    if (const ClipEvent *n = clip.eventAfter(kEvWeapon, id, t))
      if (n->t - e->t < 0.6f && evBits(*n, 0)) return evBits(*n, 0);
  return w;
}

// The shots recorded between the last tick and this one, fired again for real:
// that is where the flash, the sound, the holes and the broken glass come from.
bool g_shotsHeld = false;
Entity g_shooter; // fired last tick: did the game take it as a shot?

// Whom that bullet was meant for, looked at a few ticks later (for the log).
struct Aimed { Entity by, at; uint32_t id = 0; float t = 0, to[3] = {}, before[3] = {}; int ticks = 0; };
std::vector<Aimed> g_aimed;
void tellHits() {
  static int s_told = 0;
  for (size_t i = 0; i < g_aimed.size();) {
    Aimed &a = g_aimed[i];
    if (++a.ticks < 5) { ++i; continue; }
    float is[3] = {};
    if (s_told < 30 && nat::exists(a.by) && nat::exists(a.at)) {
      ++s_told;
      const bool any = nat::lastImpact(a.by, is) && memcmp(is, a.before, sizeof(is)) != 0;
      const float dx = is[0] - a.to[0], dy = is[1] - a.to[1], dz = is[2] - a.to[2];
      if (any) game::log("replay: the shot at %.2f landed %.2f m from where it hit ped %u; bloody %d", a.t,
                         sqrtf(dx * dx + dy * dy + dz * dz), a.id, nat::bloody(a.at));
      else game::log("replay: the shot at %.2f for ped %u wasn't seen to land; bloody %d", a.t, a.id, nat::bloody(a.at));
    }
    g_aimed.erase(g_aimed.begin() + ptrdiff_t(i));
  }
}

// Stand-ins pass through everything, bullets too. Whoever is about to be hit is
// made solid just before (the game feels it from the next tick on) and until the
// bullet has landed; they are put in their place every tick all the same.
void solidForShots(const Stage &now, float t, bool playing) {
  static const bool s_on = paths::iniInt("ReplayShots", 1) == 1 && paths::iniInt("ShotsHitPeople", 1) == 1;
  std::vector<uint16_t> want;
  if (s_on && playing)
    for (const shots::Shot &s : now.shots)
      if (t > s.t - 0.25f && t < s.t + 0.3f) want.insert(want.end(), s.bodies.begin(), s.bodies.end());
  auto set = [](Actor &a, bool on) {
    a.solid = on;
    if (!nat::exists(a.handle)) return;
    ENTITY::SET_ENTITY_COMPLETELY_DISABLE_COLLISION(a.handle, on ? TRUE : FALSE, TRUE);
    nat::collision(a.handle, on);
  };
  for (int pass = 0; pass < 2; ++pass) // off first: clips can share someone
    for (Stage &st : g_stages)
      for (Actor &a : st.actors) {
        if (a.kind != EntityKind::Ped) continue;
        const bool on = &st == &now && a.shown && std::find(want.begin(), want.end(), uint16_t(a.id)) != want.end();
        if (on != a.solid && int(on) == pass) set(a, on);
      }
}

void fireShots(Stage &st, float t, bool playing) {
  if (g_shooter.valid()) {
    static int s_told = 0;
    if (s_told++ < 12 && nat::exists(g_shooter))
      game::log("replay: that shot: the game says %s", nat::shooting(g_shooter) ? "shooting" : "not shooting");
    g_shooter = Entity{};
  }
  static const bool s_on = paths::iniInt("ReplayShots", 1) == 1;
  static const Clip *s_clip = nullptr;
  static float s_last = 0.f;
  const Clip &clip = *st.clip;
  if (g_shotsHeld && playing && s_clip == &clip && t >= s_last && t - s_last < 0.4f) return; // they come with the next grabbed frame
  const float from = s_last;
  const bool on = s_on && playing && s_clip == &clip && t > from && t - from < 0.4f; // not after a jump
  s_clip = &clip;
  s_last = t;
  if (!on) return;
  auto it = std::upper_bound(st.shots.begin(), st.shots.end(), from, [](float v, const shots::Shot &s) { return v < s.t; });
  for (; it != st.shots.end() && it->t <= t; ++it) {
    Actor *a = nullptr;
    for (Actor &o : st.actors)
      if (o.id == it->by) a = &o;
    const uint32_t weapon = it->weapon;
    if (!a || !nat::exists(a->handle)) continue;
    Vector3 at = nat::coords(a->handle), dir = game::vec(0, 1, 0), to;
    float p[3], r[3], fov;
    const bool player = a->kind == EntityKind::Player;
    if (it->known) { // where it landed, and a little on: it must reach that far
      to = game::vec(it->to[0], it->to[1], it->to[2]);
      dir = game::vec(to.x - at.x, to.y - at.y, to.z - at.z - 0.5f);
      const float len = sqrtf(dir.x * dir.x + dir.y * dir.y + dir.z * dir.z);
      if (len > 0.5f) {
        dir = game::vec(dir.x / len, dir.y / len, dir.z / len);
        to = game::vec(to.x + dir.x * 0.3f, to.y + dir.y * 0.3f, to.z + dir.z * 0.3f);
      } else {
        dir = game::vec(0, 0, 0);
      }
    } else if (player && clip.cameraAt(it->t, p, r, fov)) { // the player aimed where the camera looked
      dir = forwardOf(r);
      Vector3 eye = game::vec(p[0], p[1], p[2]), hit;
      // From just past the player, so nothing behind them is taken for the target.
      float past = (at.x - eye.x) * dir.x + (at.y - eye.y) * dir.y + (at.z - eye.z) * dir.z;
      past = past > 0.f && past < 15.f ? past + 0.6f : 0.f;
      Vector3 a0 = game::vec(eye.x + dir.x * past, eye.y + dir.y * past, eye.z + dir.z * past);
      Vector3 far_ = game::vec(eye.x + dir.x * 250.f, eye.y + dir.y * 250.f, eye.z + dir.z * 250.f);
      to = nat::probe(a0, far_, a->handle, hit) ? game::vec(hit.x + dir.x * 0.3f, hit.y + dir.y * 0.3f, hit.z + dir.z * 0.3f)
                                                : game::vec(eye.x + dir.x * 80.f, eye.y + dir.y * 80.f, eye.z + dir.z * 80.f);
    } else { // others: the way they face
      Blend b;
      if (!blendAt(clip, a->id, it->t, b)) continue;
      dir = forwardOf(b.a->rot);
      to = game::vec(at.x + dir.x * 40.f, at.y + dir.y * 40.f, at.z + 0.4f + dir.z * 40.f);
    }
    const bool holds = nat::currentWeapon(a->handle) == weapon;
    if (!it->bodies.empty() && g_aimed.size() < 8)
      for (const Actor &o : st.actors)
        if (o.kind == EntityKind::Ped && o.id == it->bodies.front()) {
          Aimed w;
          w.by = a->handle;
          w.at = o.handle;
          w.id = o.id;
          w.t = it->t;
          memcpy(w.to, it->to, sizeof(w.to));
          nat::lastImpact(a->handle, w.before);
          g_aimed.push_back(w);
          break;
        }
    if (holds) nat::shootAt(a->handle, to);
    g_shooter = a->handle;
    if (!holds) nat::bulletBetween(game::vec(at.x + dir.x * 0.7f, at.y + dir.y * 0.7f, at.z + 0.5f), to, weapon, a->handle);
    static int s_logged = 0;
    if (s_logged++ < 30)
      game::log("replay: shot at %.2f by %u with %08X %s, at %.1f %.1f %.1f", it->t, a->id, weapon,
                holds ? "from the gun" : "without the gun in hand", to.x, to.y, to.z);
  }
}

// Recorded shots are fired by the player: no police for them, and no ammo gone.
void allowShots(const Clip &c) {
  if (g_endless) return;
  for (const ClipEvent &e : c.events)
    if (e.kind == kEvWeapon && (e.flags & 1)) {
      g_endless = true;
      nat::endlessClip(game::playerPed(), true);
      nat::policeIgnore(game::playerPed(), true);
      return;
    }
}

int standInTotal() { return std::max(0, paths::iniInt("StandInTotal", 160)); }

// Stages g_stages[from] and on, from what is left of the stand-ins.
void stageFrom(size_t from, void (*progress)(float)) {
  const size_t n = g_stages.size() - from;
  int toStage = 0;
  for (size_t i = from; i < g_stages.size(); ++i) toStage += g_stages[i].clip && !g_stages[i].clip->frames.empty();
  for (size_t i = 0; i < n; ++i) {
    Stage &st = g_stages[from + i];
    if (!st.clip || st.clip->frames.empty()) continue;
    allowShots(*st.clip);
    st.shots = shots::find(*st.clip);
    // An equal share each, and what one clip doesn't need goes to the next ones.
    // First come first served, a third clip got 2 of its 192 people and cars.
    const int share = g_left / std::max(1, toStage--);
    g_budget = share;
    g_stageBy = GetTickCount64() + ULONGLONG(std::max(10, paths::iniInt("StagingSeconds", 60))) * 1000;
    const ULONGLONG from_ = GetTickCount64();
    stageOne(st, progress, float(i) / float(n), float(i + 1) / float(n));
    g_left -= share - g_budget;
    game::log("replay: placed in %.1f s", float(GetTickCount64() - from_) / 1000.f);
  }
  if (progress) progress(1.f);
}

} // namespace

bool stage(const std::vector<const Clip *> &clips, void (*progress)(float)) {
  unstage();
  pose::install();
  // The world must run while staging: new entities and the nearby lists
  // they are found in only update on simulated frames.
  nat::timeScale(1.0f);
  Entity player = game::playerPed();
  g_playerPos = nat::coords(player);
  g_playerHeading = ENTITY::GET_ENTITY_HEADING(player);
  g_playerVehicle = game::playerVehicle();
  g_playerCarUsed = false;
  g_ownCarPlays = true;
  for (const Clip *c : clips)
    if (c && ownCarDamaged(*c)) g_ownCarPlays = false;
  if (nat::exists(g_playerVehicle)) {
    g_playerCarPos = nat::coords(g_playerVehicle);
    g_playerCarHeading = ENTITY::GET_ENTITY_HEADING(g_playerVehicle);
  }
  g_borrowable.clear();
  for (const Entity &p : nat::nearbyPeds(player)) {
    if (p == player || !nat::exists(p)) continue;
    Borrowable b;
    b.ped = p;
    b.pos = nat::coords(p);
    b.heading = ENTITY::GET_ENTITY_HEADING(p);
    if (nat::inAnyVehicle(p)) {
      b.veh = nat::vehicleOf(p);
      b.seat = seatOf(p, b.veh);
      b.rider = b.veh == g_playerVehicle;
    }
    g_borrowable.push_back(b);
  }
  g_playerSeat = nat::exists(g_playerVehicle) ? seatOf(player, g_playerVehicle) : -2;
  g_replayWeapons = paths::iniInt("ReplayWeapons", 1) == 1;
  g_playerWeapon = nat::currentWeapon(player);
  g_stages.resize(clips.size());
  g_left = standInTotal();
  g_wantedBefore = nat::wantedLevel(player);
  for (size_t i = 0; i < clips.size(); ++i) g_stages[i].clip = clips[i];
  stageFrom(0, progress);
  size_t total = 0;
  for (const Stage &st : g_stages) total += st.actors.size();
  g_staged = true;
  if (!total) {
    unstage();
    return false;
  }
  select(0);
  return true;
}

bool add(const std::vector<const Clip *> &clips, void (*progress)(float)) {
  if (!g_staged || clips.empty()) return false;
  if (g_left / int(clips.size()) < standInTotal() / int(g_stages.size() + clips.size())) return false;
  if (Stage *s = cur()) { // as before going to another clip
    leaveCars();
    deactivate(*s);
  }
  g_active = -1;
  nat::timeScale(1.0f); // the world must run while staging
  for (const Clip *c : clips)
    if (c && ownCarDamaged(*c)) g_ownCarPlays = false; // from here on; an earlier clip may have it
  const size_t from = g_stages.size();
  g_stages.resize(from + clips.size());
  for (size_t i = 0; i < clips.size(); ++i) g_stages[from + i].clip = clips[i];
  stageFrom(from, progress);
  return true;
}

void unstage() {
  g_fresh.clear();
  g_badModels.clear();
  g_noShows.clear();
  leaveCars();
  std::vector<Entity> removed; // one may play in several clips, and still "exists" on the frame it is deleted
  for (Stage &st : g_stages) {
    deactivate(st);
    for (Actor &a : st.actors) {
      if (a.spawned && std::find(removed.begin(), removed.end(), a.handle) != removed.end()) continue;
      if (a.spawned && nat::exists(a.handle)) {
        removed.push_back(a.handle);
        nat::remove(a.handle);
      }
      else if (a.kind == EntityKind::Vehicle && nat::exists(a.handle)) { // a borrowed car: lights and doors back
        if (a.lightsSet)
          for (int i = 0; i < kLightGroupCount; ++i) nat::releaseLightGroup(a.handle, kLightGroups[i]);
        if (a.stateSet)
          for (int d = 0; d < 8; ++d) nat::doorShut(a.handle, d, true);
        if (g_ownDirt >= 0.f) nat::setDirt(a.handle, g_ownDirt);
      }
    }
  }
  g_ownDirt = -1.f;
  releaseWorn();
  if (g_endless) {
    g_endless = false;
    Entity p = game::playerPed();
    nat::endlessClip(p, false);
    nat::policeIgnore(p, false);
    if (!g_wantedBefore && nat::wantedLevel(p)) nat::clearWanted(p);
  }
  // Borrowed companions back: physics, AI, visibility, then their seat or spot.
  // After the player's car is back (below), so do the seats last.
  auto putBackBorrowed = [] {
    for (Borrowable &b : g_borrowable) {
      if (!b.used || !nat::exists(b.ped)) continue;
      physicsBack(b.ped);
      nat::invincible(b.ped, false);
      nat::ragdoll(b.ped, true);
      nat::blockEvents(b.ped, false);
      nat::visible(b.ped, true);
      if (nat::inAnyVehicle(b.ped)) nat::warpOut(b.ped);
      if (nat::exists(b.veh) && b.seat >= -1) nat::putPedInVehicle(b.ped, b.veh, b.seat);
      else {
        nat::setCoords(b.ped, b.pos);
        ENTITY::SET_ENTITY_HEADING(b.ped, b.heading);
      }
    }
    g_borrowable.clear();
  };
  Entity player = game::playerPed();
  if (g_playerMoved && nat::exists(player)) {
    // The player's car back where it was, then the player: in it, or where they stood.
    if (g_playerCarUsed && nat::exists(g_playerVehicle)) {
      physicsBack(g_playerVehicle);
      nat::setVelocity(g_playerVehicle, game::vec(0, 0, 0));
      nat::setCoords(g_playerVehicle, g_playerCarPos);
      ENTITY::SET_ENTITY_HEADING(g_playerVehicle, g_playerCarHeading);
    }
    physicsBack(player);
    nat::ragdoll(player, true);
    nat::blockEvents(player, false);
    if (nat::inAnyVehicle(player)) nat::warpOut(player);
    if (nat::exists(g_playerVehicle)) nat::putPedInVehicle(player, g_playerVehicle, g_playerSeat >= -1 ? g_playerSeat : -1);
    else {
      nat::setCoords(player, g_playerPos);
      ENTITY::SET_ENTITY_HEADING(player, g_playerHeading);
    }
  }
  putBackBorrowed();
  if (nat::exists(player)) playervis::show(player); // last, after every seat and place is settled
  if (nat::exists(g_playerVehicle)) nat::visible(g_playerVehicle, true);
  if (g_playerMoved && nat::exists(player)) {
    idle();
    playervis::logState("given back");
  }
  if (g_playerWeapon && nat::exists(player) && nat::currentWeapon(player) != g_playerWeapon &&
      nat::hasWeapon(player, g_playerWeapon))
    nat::equipWeapon(player, g_playerWeapon);
  g_playerWeapon = 0;
  for (const Entity &e : g_hidden)
    if (nat::exists(e)) {
      nat::collision(e, true);
      nat::freeze(e, false);
      nat::visible(e, true);
    }
  g_hidden.clear();
  g_playerMoved = false;
  g_playerCarUsed = false;
  g_stages.clear();
  g_active = -1;
  g_staged = false;
}

void hideAmbient() {
  if (!g_staged) return;
  // Every tick: looked for once a second, new cars drove through the shot until
  // then, and an export makes only a few frames a second, so for several of them.
  Entity player = game::playerPed();
  // The game brings its own back into view.
  for (const Entity &h : g_hidden)
    if (nat::exists(h) && !taken(h)) nat::visible(h, false);
  g_hidden.erase(std::remove_if(g_hidden.begin(), g_hidden.end(), [](const Entity &e) { return !nat::exists(e); }), g_hidden.end());
  auto keep = [&](const Entity &e) {
    if (e == player || (e == g_playerVehicle && g_playerCarUsed) || taken(e)) return true;
    for (const Borrowable &b : g_borrowable)
      if (b.used && b.ped == e) return true; // the others here, and what they drive, are live traffic
    for (const Entity &h : g_hidden)
      if (h == e) return true; // already hidden
    return false;
  };
  size_t found = 0;
  auto hide = [&](const Entity &e) {
    if (keep(e) || !nat::exists(e)) return;
    nat::visible(e, false);
    nat::freeze(e, true); // or its driver goes on, and without collision it falls through the road
    nat::collision(e, false);
    g_hidden.push_back(e);
    ++found;
  };
  for (const Entity &v : nat::nearbyVehicles(player, 128)) hide(v);
  for (const Entity &p : nat::nearbyPeds(player, 128)) hide(p);
  // Those lists reach some 50 m. Farther off live cars drove on through the
  // scene, and vanished on coming near: others are asked too, three a tick.
  if (Stage *st = cur()) {
    static size_t s_ask = 0;
    int asked = 0;
    for (size_t i = 0; i < st->actors.size() && asked < 3; ++i) {
      const Actor &a = st->actors[s_ask++ % st->actors.size()];
      if (a.kind == EntityKind::Vehicle || a.handle == player || !nat::exists(a.handle)) continue;
      ++asked;
      for (const Entity &v : nat::nearbyVehicles(a.handle, 128)) hide(v);
      for (const Entity &p : nat::nearbyPeds(a.handle, 128)) hide(p);
    }
  }
  static ULONGLONG s_log = 0;
  static size_t s_new = 0;
  s_new += found;
  if (s_new && GetTickCount64() >= s_log) {
    s_log = GetTickCount64() + 5000;
    game::log("replay: %zu of the game's own cars and people kept out (%zu so far)", s_new, g_hidden.size());
    s_new = 0;
  }
}

bool staged() { return g_staged; }
int count() { return int(g_stages.size()); }
int active() { return g_active; }
const Clip *clip() { return cur() ? cur()->clip : nullptr; }
const std::vector<Target> &targets() { return cur() ? cur()->targets : g_noTargets; }

void select(int index, void (*progress)(float)) {
  if (index < 0 || index >= int(g_stages.size()) || index == g_active) return;
  if (Stage *s = cur()) {
    leaveCars();
    deactivate(*s);
  }
  g_active = index;
  remakeMissing(g_stages[size_t(index)], progress);
  activate(g_stages[size_t(index)]);
}

Entity actorOf(uint32_t id) {
  if (Stage *s = cur())
    for (const Actor &a : s->actors)
      if (a.id == id) return a.handle;
  return Entity{};
}

void holdShots(bool on) { g_shotsHeld = on; }

bool followPose(uint32_t id, float t, Vector3 &pos, float &headingDeg) {
  if (!targetPose(id, t, pos, headingDeg)) return false;
  const Clip &c = *cur()->clip;
  if (id >= c.entities.size() || EntityKind(c.entities[id].kind) == EntityKind::Vehicle) return true;
  constexpr int kN = 6;
  constexpr float kReach = 0.7f; // seconds either way
  float x = 0.f, y = 0.f;
  bool foot = false;
  for (int i = -kN; i <= kN; ++i) {
    const float at = fmaxf(0.f, t + kReach * float(i) / float(kN + 1));
    Blend b, v;
    if (!blendAt(c, id, at, b)) continue;
    const Blend *h = &b;
    if (climb::riding(b.a) && blendAt(c, b.a->vehicle, at, v)) h = &v;
    else foot = true;
    const float r = lerpAngle(h->a->rot[2], h->b->rot[2], h->k) * game::kDeg2Rad, w = float(kN + 1 - abs(i));
    x += cosf(r) * w;
    y += sinf(r) * w;
  }
  if (foot && x * x + y * y > 1.f) headingDeg = atan2f(y, x) / game::kDeg2Rad;
  // In the vehicle all along: its heading, not that of someone turning in the
  // seat to climb out. The camera swung round to the front with them.
  Blend b, v;
  if (!foot && blendAt(c, id, t, b) && climb::riding(b.a) && blendAt(c, b.a->vehicle, t, v))
    headingDeg = lerpAngle(v.a->rot[2], v.b->rot[2], v.k);
  return true;
}

bool targetPose(uint32_t id, float t, Vector3 &pos, float &headingDeg) {
  Stage *s = cur();
  if (!s || !s->clip) return false;
  Blend b;
  if (!blendAt(*s->clip, id, t, b)) return false;
  pos = game::vec(lerp(b.a->pos[0], b.b->pos[0], b.k), lerp(b.a->pos[1], b.b->pos[1], b.k),
                  lerp(b.a->pos[2], b.b->pos[2], b.k));
  headingDeg = lerpAngle(b.a->rot[2], b.b->rot[2], b.k);
  // Climbing in or out, in clips that have the vehicle's place for it.
  for (const Actor &a : s->actors) {
    if (a.id != id || a.climbs.empty()) continue;
    const climb::Climb *k = climb::at(a.climbs, t);
    const Sample *in = b.a->flags & kSampleInVehicle ? b.a : b.b;
    Blend v;
    if (!k || (in->flags & kSampleOwnPlace) || !blendAt(*s->clip, k->vehicle, t, v)) break;
    const float u = climb::outside(*k, t);
    pos = game::vec(lerp(lerp(v.a->pos[0], v.b->pos[0], v.k), k->foot[0], u), lerp(lerp(v.a->pos[1], v.b->pos[1], v.k), k->foot[1], u),
                    lerp(lerp(v.a->pos[2], v.b->pos[2], v.k), k->foot[2], u));
    break;
  }
  return true;
}

void apply(float t, bool playing) {
  watchFresh();
  Stage *st = cur();
  if (!st || !st->clip) return;
  const Clip &clip = *st->clip;
  PoseFrame pose;
  const Entity player = game::playerPed();
  constexpr float kBeyond = 3.f; // seconds a passing car is carried on past what was recorded
  static const bool s_seatedPoses = paths::iniInt("SeatedPoses", 1) == 1;
  static const bool s_sizes = paths::iniInt("BoneSizes", 1) == 1;
  static const bool s_arms = paths::iniInt("FirstPersonArms", 1) == 1;
  // Recorded in first person, the arms are off the shoulders (arms.h).
  auto fixArms = [&](Actor &a) {
    if (!s_arms || a.kind != EntityKind::Player) return;
    if (a.armsState != a.poseState) {
      a.arms = pose::armsOf(a.poseState, &a.armsKey);
      a.armsState = a.poseState;
      static int s_logged = 0;
      if (s_logged++ < 5) game::log("replay: the player's arms %s", a.arms.known ? "found in the skeleton" : "not found in the skeleton; first person stays as recorded");
    }
    if (!a.arms.known) return;
    arms::Skeleton sk = a.arms;
    int first = 0;
    if (!pose.groups.empty()) {
      bool in = false;
      for (const PoseGroup &g : pose.groups) {
        if ((in = g.key == a.armsKey)) break;
        first += int(g.bones);
      }
      if (!in) return;
    }
    for (arms::Arm &arm : sk.arm)
      for (int &bone : arm.bone) bone += first;
    float gap = 0.f;
    static bool s_said = false;
    if (arms::fix(pose, sk, &gap) && !s_said) {
      s_said = true;
      game::log("replay: first person had the arms %.0f cm off the shoulders at %.2f s; put back (first time)", gap * 100.f, t);
    }
  };
  auto drivePose = [&](Actor &a, const Blend &b) {
    if (a.poseSlot < 0) return;
    if (face::playing() && !clip.faces.empty()) {
      static face::Now s_face;
      if (face::at(clip.faces, uint16_t(a.id), t, s_face)) face::set(a.poseSlot, s_face);
    }
    if (b.pa && b.pb && !b.pa->bones.empty()) {
      const PoseLayout *la = clip.layoutAt(a.id, b.ta), *lb = clip.layoutAt(a.id, b.tb);
      if (la != lb) pose = b.k < 0.5f ? *b.pa : *b.pb; // put together anew between the two: no mixing them
      else blendPose(*b.pa, *b.pb, b.k, pose);
      if (la != lb && b.k >= 0.5f) la = lb;
      if (la) pose.groups = la->groups;
      else pose.groups.clear();
      if (!s_sizes) pose.sizes.clear();
      fixArms(a);
      pose::setPose(a.poseSlot, pose);
    } else if (const PoseFrame *held = poseBefore(clip, a.id, t)) {
      pose = *held; // clips recorded before poses were held
      if (const PoseLayout *l = clip.layoutAt(a.id, t)) pose.groups = l->groups;
      if (!s_sizes) pose.sizes.clear();
      fixArms(a);
      pose::setPose(a.poseSlot, pose);
    }
  };
  // The skeleton can be put together anew: getting in or out of a car, being
  // dressed, coming close. Looked up only for those in a seat, everyone else
  // went on in the stance they were left in, sliding along.
  auto findPose = [&](Actor &a, const ClipEntity &ce) {
    if (!ce.poseBones || a.poseCheck-- > 0) return;
    a.poseCheck = 3;
    const uint64_t state = pose::stateOf(a.handle);
    if (!state || (state == a.poseState && a.poseSlot >= 0)) return;
    if (a.poseSlot >= 0) pose::undrive(a.poseSlot);
    a.poseSlot = pose::drive(state);
    static int s_logged = 0;
    if (a.poseState && s_logged++ < 20) game::log("replay: actor %u has a new skeleton; its movement goes on there", a.id);
    a.poseState = state;
  };
  // Diagnostics: every 3 s of wall time, where the first actors should be and are.
  static ULONGLONG s_nextLog = 0;
  bool logNow = GetTickCount64() >= s_nextLog;
  if (logNow) s_nextLog = GetTickCount64() + 3000;
  int logged = 0;
  for (Actor &a : st->actors) {
    if (!nat::exists(a.handle) || a.id >= clip.entities.size()) continue;
    Blend b;
    const ClipEntity &ce = clip.entities[a.id];
    bool present = blendAt(clip, a.id, t, b) && t >= clip.frames[ce.firstFrame].t - 0.05f &&
                   t <= clip.frames[ce.lastFrame].t + 0.05f;
    // A parked car is there before it was first noticed, and after: shown only
    // while it was recorded, parked cars popped up a few lengths ahead.
    if (!present && a.kind == EntityKind::Vehicle) {
      const float t0 = clip.frames[ce.firstFrame].t, t1 = clip.frames[ce.lastFrame].t;
      if (a.restFirst && t < t0) present = blendAt(clip, a.id, t0, b);
      else if (a.restLast && t > t1) present = blendAt(clip, a.id, t1, b);
    }
    // A passing car keeps its course for a few seconds before it was first
    // recorded and after it was last: it comes from down the road instead of
    // appearing in the middle of it. Whoever sits in it comes along.
    float beyond = 0.f;
    if (!present) {
      const float t0 = clip.frames[ce.firstFrame].t, t1 = clip.frames[ce.lastFrame].t;
      if (a.kind == EntityKind::Vehicle) {
        if (a.comesIn && t < t0 && t > t0 - kBeyond && blendAt(clip, a.id, t0, b)) beyond = t - t0;
        else if (a.goesOut && t > t1 && t < t1 + kBeyond && blendAt(clip, a.id, t1, b)) beyond = t - t1;
        present = beyond != 0.f;
      } else if (a.kind == EntityKind::Ped && blendAt(clip, a.id, t < t0 ? t0 : t1, b) && (b.a->flags & kSampleInVehicle)) {
        for (const Actor &car : st->actors)
          if (car.kind == EntityKind::Vehicle && car.id == b.a->vehicle) present = car.shown;
      }
    }
    // Someone riding a car that has no stand-in would slide along sitting on air.
    if (present && a.kind == EntityKind::Ped && (b.a->flags & kSampleInVehicle) && b.a->vehicle != 0xFFFF &&
        !nat::exists(actorOf(b.a->vehicle)))
      present = false;
    if (a.slides && !(b.a->flags & kSampleInVehicle)) present = false;
    if (a.handle != player) nat::visible(a.handle, present);
    else if (present) playervis::show(player);
    else playervis::hide(player);
    a.shown = present;
    if (!present) {
      noSmoke(a);
      noDust(a);
      continue;
    }

    if (a.kind != EntityKind::Vehicle && g_replayWeapons) {
      const uint32_t w = weaponAt(clip, uint16_t(a.id), t);
      const bool due = GetTickCount64() >= a.weaponAt; // the game may put it away again by itself
      if (w && (w != a.weapon || due)) {
        a.weaponAt = GetTickCount64() + 700;
        const uint32_t has = nat::currentWeapon(a.handle);
        if (has != w && (w == kUnarmed ? has != 0 : nat::hasWeapon(a.handle, w)))
          nat::equipWeapon(a.handle, w);
      }
      a.weapon = w;
    }
    // Climbing in or out: out of the seat, and moved along like someone on foot.
    const climb::Climb *climbing = a.kind == EntityKind::Vehicle ? nullptr : climb::at(a.climbs, t);
    bool inVeh = (b.a->flags & kSampleInVehicle) && b.a->vehicle != 0xFFFF && !climbing;
    bool unseated = false; // should sit, but the game hasn't put them there: carried along by us
    if (a.kind != EntityKind::Vehicle && inVeh) {
      Entity veh = actorOf(b.a->vehicle);
      if (nat::exists(veh) && !a.inVehicle) {
        nat::putPedInVehicle(a.handle, veh, b.a->seat);
        a.inVehicle = true;
        a.seatTicks = a.seatTries = a.leaving = 0;
        a.poseCheck = 0;
      }
      // Asking isn't getting: right after leaving another car the seat was
      // refused, and the driver hung in the air where the car had been.
      if (a.inVehicle) {
        if (nat::inAnyVehicle(a.handle) && nat::vehicleOf(a.handle) == veh) {
          if (a.seatTries) game::log("replay: actor %u in the seat after asking %d more times", a.id, a.seatTries);
          a.seatTicks = a.seatTries = 0;
        } else if (++a.seatTicks > 3) {
          unseated = true;
          if (a.seatTicks >= (a.seatTries < 5 ? 5 : 30)) {
            nat::putPedInVehicle(a.handle, veh, b.a->seat);
            a.seatTicks = 0;
            unseated = false; // placing them now would undo it
            if (++a.seatTries == 5) game::log("replay: actor %u isn't let into the seat; carried along instead", a.id);
          }
        }
      }
      if (a.inVehicle && !unseated) {
        if (!a.seatKnown && a.seatTicks == 0 && a.seatTries == 0 && !a.climbs.empty() && nat::exists(veh)) { // where the seat is, for older clips
          Vector3 l = game::worldToLocal(veh, game::localToWorld(a.handle, game::vec(0, 0, 0)));
          a.seat[0] = l.x; a.seat[1] = l.y; a.seat[2] = l.z;
          a.seatKnown = fabsf(l.x) + fabsf(l.y) > 0.05f && fabsf(l.x) < 3.f && fabsf(l.y) < 8.f && fabsf(l.z) < 3.f;
        }
        // The vehicle carries the ped; the pose is the recorded one. Left to
        // the game, drivers acted out starting the car and fidgeted.
        if (s_seatedPoses) {
          findPose(a, ce);
          drivePose(a, b);
        }
        continue;
      }
      // Not let into the seat, and no movement recorded: they would stand in the
      // car, head through the roof.
      if (unseated && !ce.poseBones && a.kind == EntityKind::Ped) {
        nat::visible(a.handle, false);
        a.shown = false;
        continue;
      }
    } else if (a.inVehicle) {
      nat::warpOut(a.handle); // out of the vehicle before placing on foot
      a.inVehicle = false;
      a.leaving = 40;
      a.poseCheck = 0;
    } else if (a.leaving > 0 && a.kind != EntityKind::Vehicle) {
      if (--a.leaving % 4 == 0 && nat::inAnyVehicle(a.handle)) nat::exitVehicleNow(a.handle);
    }

    Vector3 p = game::vec(lerp(b.a->pos[0], b.b->pos[0], b.k), lerp(b.a->pos[1], b.b->pos[1], b.k),
                          lerp(b.a->pos[2], b.b->pos[2], b.k));
    Vector3 r = game::rotToGame(lerpAngle(b.a->rot[0], b.b->rot[0], b.k), lerpAngle(b.a->rot[1], b.b->rot[1], b.k),
                                lerpAngle(b.a->rot[2], b.b->rot[2], b.k));
    if ((climbing || unseated) && !((b.a->flags & kSampleInVehicle ? b.a : b.b)->flags & kSampleOwnPlace)) {
      // Older clips have the vehicle's place here: from the seat to where they
      // stand, evenly. The limbs and the turning are as recorded.
      Blend v;
      if (blendAt(clip, climbing ? climbing->vehicle : b.a->vehicle, t, v)) {
        Vector3 car = game::vec(lerp(v.a->pos[0], v.b->pos[0], v.k), lerp(v.a->pos[1], v.b->pos[1], v.k), lerp(v.a->pos[2], v.b->pos[2], v.k));
        const float h = lerpAngle(v.a->rot[2], v.b->rot[2], v.k) * game::kDeg2Rad, u = climbing ? climb::outside(*climbing, t) : 0.f;
        const float foot[3] = {climbing ? climbing->foot[0] : car.x, climbing ? climbing->foot[1] : car.y, climbing ? climbing->foot[2] : car.z};
        const float fx = foot[0] - car.x, fy = foot[1] - car.y;
        float l[3] = {a.seat[0], a.seat[1], a.seat[2]};
        if (!a.seatKnown) { // never seen seated: a third of the way to where they stand
          l[0] = (fx * cosf(h) + fy * sinf(h)) * 0.33f;
          l[1] = (-fx * sinf(h) + fy * cosf(h)) * 0.33f;
          l[2] = 0.f;
        }
        p = game::vec(lerp(car.x + l[0] * cosf(h) - l[1] * sinf(h), foot[0], u),
                      lerp(car.y + l[0] * sinf(h) + l[1] * cosf(h), foot[1], u), lerp(car.z + l[2], foot[2], u));
      }
    }
    if (beyond != 0.f) {
      p.x += b.a->vel[0] * beyond;
      p.y += b.a->vel[1] * beyond;
      p.z += b.a->vel[2] * beyond;
    }
    const float turned[3] = {lerpAngle(b.a->rot[0], b.b->rot[0], b.k), lerpAngle(b.a->rot[1], b.b->rot[1], b.k),
                             lerpAngle(b.a->rot[2], b.b->rot[2], b.k)}; // as r, in degrees
    const Actor::Wheels *wa = nullptr, *wb = nullptr;
    float wk = 0.f;
    if (!a.wheel.empty()) {
      auto it = std::upper_bound(a.wheel.begin(), a.wheel.end(), t, [](float v, const Actor::Wheels &w) { return v < w.t; });
      wb = it == a.wheel.end() ? &a.wheel.back() : &*it;
      wa = it == a.wheel.begin() ? wb : &*(it - 1);
      if (fabsf(wa->t - t) > 0.3f && fabsf(wb->t - t) > 0.3f) wa = wb = nullptr; // nobody drove it then
      else wk = wb->t > wa->t ? fminf(1.f, fmaxf(0.f, (t - wa->t) / (wb->t - wa->t))) : 0.f;
    }
    // Every tick, also where it stands already: the game only lays a car's wheels
    // out anew, with the suspension written below, when the car is placed. Left
    // alone, parked cars hung their wheels through the road (0.1.9).
    nat::setCoords(a.handle, p);
    nat::setRotation(a.handle, r);
    if (logNow && logged < 3) {
      ++logged;
      Vector3 now = nat::coords(a.handle);
      game::log("replay: clip %d t %.2f %s actor %u want %.1f %.1f %.1f is %.1f %.1f %.1f pose %s", g_active, t,
                playing ? "playing" : "paused", a.id, p.x, p.y, p.z, now.x, now.y, now.z,
                a.poseSlot >= 0 ? (b.pa && !b.pa->bones.empty() ? "driven" : "slot, no data") : "none");
    }
    // Velocity drives motion blur and engine sound; zero when scrubbing / paused.
    Vector3 v = playing ? game::vec(lerp(b.a->vel[0], b.b->vel[0], b.k), lerp(b.a->vel[1], b.b->vel[1], b.k),
                                    lerp(b.a->vel[2], b.b->vel[2], b.k))
                        : game::vec(0, 0, 0);
    nat::setVelocity(a.handle, v);
    if (a.kind == EntityKind::Vehicle && a.travel.size() == clip.frames.size()) {
      size_t f = clip.frameAt(t), g = f + 1 < a.travel.size() ? f + 1 : f;
      float t0 = clip.frames[f].t, t1 = clip.frames[g].t, k = t1 > t0 ? fminf(1.f, fmaxf(0.f, (t - t0) / (t1 - t0))) : 0.f;
      Vector3 fw = forwardOf(b.a->rot);
      if (a.steer.size() == a.travel.size()) nat::steerBias(a.handle, lerp(a.steer[f], a.steer[g], k));
      if (!a.springs.empty()) {
        auto it = std::upper_bound(a.springs.begin(), a.springs.end(), t, [](float at, const auto &p) { return at < p.first; });
        const auto &sb = it == a.springs.end() ? a.springs.back() : *it, &sa = it == a.springs.begin() ? sb : *(it - 1);
        if (fabsf(sa.first - t) < 0.3f || fabsf(sb.first - t) < 0.3f) {
          const float sk = sb.first > sa.first ? fminf(1.f, fmaxf(0.f, (t - sa.first) / (sb.first - sa.first))) : 0.f;
          wheels::Springs up;
          for (int i = 0; i < wheels::kMaxWheels; ++i)
            for (int j = 0; j < 2; ++j) up.up[i][j] = lerp(sa.second.up[i][j], sb.second.up[i][j], sk);
          wheels::setSprings(a.handle, &up);
        }
      } else if (wa) {
        wheels::setSprings(a.handle, nullptr); // an older clip: only for the log
      }
      const float ahead = v.x * fw.x + v.y * fw.y + v.z * fw.z;
      if (wa) { // each wheel as it was: spinning on the spot, locked under braking
        float angle[wheels::kMaxWheels], spin[wheels::kMaxWheels];
        for (int i = 0; i < wheels::kMaxWheels; ++i) {
          angle[i] = lerp(wa->angle[i], wb->angle[i], wk);
          spin[i] = playing ? lerp(wa->spin[i], wb->spin[i], wk) : 0.f;
        }
        wheels::setEach(a.handle, angle, spin);
        dustWheels(a, p, turned, v, spin, playing);
        layMarks(a, clip, t);
        smokeWheels(a, spin, sqrtf(v.x * v.x + v.y * v.y), t, playing);
      } else {
        noSmoke(a);
        dustWheels(a, p, turned, v, nullptr, playing);
        wheels::set(a.handle, lerp(a.travel[f], a.travel[g], k) + beyond * ahead, ahead);
      }
    }
    if (a.kind == EntityKind::Vehicle) {
      // Only when it isn't as recorded: every call to switch it on starts it
      // again, and at one a frame the driver never stopped turning the key.
      bool on = (b.a->flags & kSampleEngineOn) != 0;
      if (nat::engineRunning(a.handle) != on && GetTickCount64() >= a.engineAt) {
        a.engineAt = GetTickCount64() + 1000; // time to take
        nat::engineOn(a.handle, on);
        if (++a.engineSet <= 3 && a.id < 4)
          game::log("replay: car %u engine %s (now %s)", a.id, on ? "on" : "off", nat::engineRunning(a.handle) ? "running" : "off");
      }
      if (b.a->flags & kSampleLightGroups) { // headlights, underglow, indicators... as recorded
        uint32_t bits = sampleLights(*b.a);
        for (int i = 0; i < kLightGroupCount; ++i) {
          uint32_t m = 1u << i;
          if (!a.lightsSet || ((bits ^ a.lightBits) & m)) nat::setLightGroup(a.handle, kLightGroups[i], (bits & m) != 0);
        }
        // Headlights, full beam and parking lights are looked at again: X, or
        // the game itself, may have switched them since.
        const ULONGLONG now = GetTickCount64();
        if (!a.lightsSet || bits != a.lightBits) a.lightsAt = now + 300, a.lightFails = 0; // time to take
        else if (a.lightsHeld) { // the game keeps switching them: said every tick, or they blink
          for (int i = 0; i < 3; ++i) nat::setLightGroup(a.handle, kLightGroups[i], (bits >> i & 1) != 0);
        } else if (now >= a.lightsAt) {
          bool same = true;
          for (int i = 0; i < 3; ++i) {
            const bool want = (bits >> i & 1) != 0;
            if (nat::lightGroupOn(a.handle, kLightGroups[i]) == want) continue;
            same = false;
            nat::setLightGroup(a.handle, kLightGroups[i], want);
            static int s_told = 0;
            if (s_told++ < 40)
              game::log("replay: car %u's light group %d had gone %s at %.2f s, %s; put back", a.id, i, want ? "off" : "on", t,
                        playing ? "playing" : "paused");
          }
          a.lightFails = same ? 0 : a.lightFails + 1;
          if (a.lightFails >= 2) {
            a.lightsHeld = true;
            game::log("replay: car %u's lights are held from here", a.id);
          }
          if (!same) a.lightsAt = now + 300;
        }
        a.lightBits = bits;
        a.lightsSet = true;
      }
      const ClipEvent *ve = clip.eventAt(kEvVehicle, uint16_t(a.id), t);
      if (ve) {
        const ClipEvent *first = clip.eventAt(kEvVehicle, uint16_t(a.id), -1e9f);
        applyVehicleState(a, *ve, clip.eventAfter(kEvVehicle, uint16_t(a.id), t), t, first ? evBits(*first, 4) & 0xFFu : 0u);
      }
      breakGlass(a);
    } else {
      findPose(a, ce);
    }
    drivePose(a, b);
  }
  solidForShots(*st, t, playing);
  tellHits();
  fireShots(*st, t, playing); // everyone is in place, and armed
}

} // namespace ve::replay
