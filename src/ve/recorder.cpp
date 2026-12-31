// ViceEditor - recording gameplay into clips (see recorder.h).
#include "recorder.h"
#include "lang.h"
#include "animals.h"
#include "radio.h"
#include "binds.h"
#include "blasts.h"
#include "capture.h"
#include "clip.h"
#include "facehook.h"
#include "gameui.h"
#include "input.h"
#include "nat.h"
#include "paths.h"
#include "posehook.h"
#include "sound.h"
#include "thumbs.h"
#include "wheels.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <vector>

namespace ve::recorder {
namespace {

// RecordKey and RecordPadCombo are in binds.cpp: F5 (F12 on Linux), RB + D-pad Right. L3 + R3 is the
// game's special ability, LB + RB clashes too, and RB + D-pad Left opens VISE's menu.
int g_padHoldMs = 600;         // RecordPadHoldMs
float g_rate = 30.0f;          // RecordRate
float g_radius = 60.0f;        // RecordRadius (m), people
float g_carRadius = 150.0f;    // RecordVehicleRadius (m): cars are seen from much further off
int g_maxPeds = 24, g_maxAnimals = 16, g_maxVehicles = 40;

bool g_recording = false;
ClipWriter g_writer;
std::string g_path, g_lastSaved;
float g_time = 0, g_nextSample = 0;
bool g_pictured = false; // the clip's picture was asked for
double g_padHeldSince = -1;
bool g_padLatched = false;

// A tracked entity: its game handle, clip id, and pose-capture slot.
struct Tracked {
  Entity handle;
  uint32_t id;
  EntityKind kind;
  bool animal = false;          // peds: no clothes, no weapons
  int poseSlot = -1;
  uint64_t poseState = 0;       // the pose state the slot watches
  uint64_t lastPoseFrame = 0;
  int staleSamples = 0;         // samples since the slot last saw a new pose
  bool everPosed = false;
  float lastSeen = 0;
  bool haveLast = false;        // vehicles: where and how fast at the last sample
  Vector3 lastPos{}, lastVel{};
  float lastT = 0;
  int lightTick = 0;            // vehicles: samples until the light groups are read again
  uint32_t lightBits = 0;       // vehicles: light groups last read
  float slipUntil = -1;         // vehicles: its wheels are recorded until then
  int stateTick = 0;            // samples until doors / damage / weapon are read again
  bool haveState = false;
  uint32_t windowBase = 0;      // vehicles: windows missing / open when first seen
  ClipEvent lastState;          // the last state event written
  float impactUntil = -1;       // peds: a shot was fired; look for where it lands until then
  float impact[3] = {};         // the last one seen
  int lookTries = 0;            // peds: reads of the look left (0 = have it)
  int lookTick = 0;             // samples until the next
  size_t lookItems = 0;         // peds: pieces in the look written so far
  int lookAge = 0;              // samples since first seen
  std::vector<PoseGroup> groups; // peds: how the skeleton was put together at the last sample
};
int g_fuller = 0; // peds whose clothes were read again with more pieces
size_t g_asker = 0; // whose surroundings are looked at next (see lookFurther)
int g_further = 0;  // cars first seen that way
bool g_recState = true, g_recWeapons = true, g_recCamera = true, g_recSound = true;
bool g_noRadio = false; // RadioPerClip=1
radio::Moment g_radioWas; // what would have been heard
int g_impacts = 0; // bullets seen to land
int g_blasts = 0;  // explosions
int g_hitches = 0; // samples whose time was corrected (see catchUp)
float g_nextWorld = 0;
int g_lateLooks = 0; // peds whose clothes were only readable some time after they were first seen

Entity g_playerCar; // the vehicle the player uses now, or used last

// Vehicle condition: an event when it changes (steering by more than a little).
void recordVehicle(Tracked &t) {
  if (t.stateTick-- > 0) return;
  t.stateTick = t.handle == g_playerCar ? 1 : 3; // its doors show up close
  ClipEvent e;
  e.t = g_time;
  e.entity = uint16_t(t.id);
  e.kind = kEvVehicle;
  if (nat::pedInSeat(t.handle, -1).valid()) {
    e.v[0] = nat::steeringAngle(t.handle);
    e.flags |= 1;
  }
  e.v[1] = nat::dirt(t.handle);
  int doors = nat::doorCount(t.handle);
  doors = doors < 0 ? 0 : (doors > 8 ? 8 : doors);
  uint32_t bits = 0;
  for (int d = 0; d < doors; ++d) {
    float a = nat::doorAngle(t.handle, d);
    setEvDoor(e, d, uint8_t((a < 0 ? 0 : (a > 1 ? 1 : a)) * 255.f + 0.5f));
    if (nat::doorBroken(t.handle, d)) bits |= 1u << (16 + d);
  }
  // Windows already "not intact" when first seen are missing or rolled down, not
  // broken (an undamaged car read 0x3C): only ones that break during the clip count.
  uint32_t win = 0;
  for (int w = 0; w < 8; ++w)
    if (!nat::windowIntact(t.handle, w)) win |= 1u << w;
  if (!t.haveState) t.windowBase = win;
  bits |= win & ~t.windowBase;
  for (int i = 0; i < 8; ++i)
    if (nat::tyreBurst(t.handle, i)) bits |= 1u << (8 + i);
  if (nat::sirenOn(t.handle)) bits |= 1u << 24;
  setEvBits(e, 4, bits);
  if (t.haveState) {
    const ClipEvent &l = t.lastState;
    bool same = fabsf(e.v[0] - l.v[0]) < 0.03f && fabsf(e.v[1] - l.v[1]) < 0.02f && evBits(e, 4) == evBits(l, 4) &&
                (e.flags & 1) == (l.flags & 1);
    for (int d = 0; d < 8 && same; ++d) same = abs(int(evDoor(e, d)) - int(evDoor(l, d))) < 6;
    if (same) return;
  }
  if (!t.haveState && t.id < 4)
    game::log("recorder: vehicle %u doors %d steer %.2f dirt %.2f damage %08X", t.id, doors, e.v[0], e.v[1], bits);
  t.lastState = e;
  t.haveState = true;
  g_writer.addEvent(e);
}

// What a ped holds, and whether it's firing: an event when either changes.
void recordWeapon(Tracked &t) {
  bool firing = nat::shooting(t.handle);
  if (!t.haveState) nat::lastImpact(t.handle, t.impact); // from before the clip
  uint32_t w = t.haveState ? evBits(t.lastState, 0) : 0;
  if (t.stateTick-- <= 0) {
    t.stateTick = 3;
    w = nat::currentWeapon(t.handle);
  }
  if (t.haveState && evBits(t.lastState, 0) == w && (t.lastState.flags & 1) == uint8_t(firing)) return;
  ClipEvent e;
  e.t = g_time;
  e.entity = uint16_t(t.id);
  e.kind = kEvWeapon;
  e.flags = firing ? 1 : 0;
  setEvBits(e, 0, w);
  if (t.id < 4 && (!t.haveState || evBits(t.lastState, 0) != w)) game::log("recorder: ped %u holds %08X", t.id, w);
  t.lastState = e;
  t.haveState = true;
  g_writer.addEvent(e);
  if (firing) t.impactUntil = g_time + 0.25f;
}

// The camera the player was looking through, every sample; clock and weather once a second.
void recordWorld() {
  if (g_recCamera) {
    ClipEvent c;
    c.t = g_time;
    c.kind = kEvCamera;
    Vector3 p = nat::renderedCamCoord(), r = game::rotFromGame(nat::renderedCamRot());
    c.v[0] = p.x; c.v[1] = p.y; c.v[2] = p.z;
    c.v[3] = r.x; c.v[4] = r.y; c.v[5] = r.z;
    c.v[6] = nat::renderedCamFov();
    g_writer.addEvent(c);
  }
  if (g_time >= g_nextWorld) {
    g_nextWorld = g_time + 1.0f;
    ClipEvent w;
    w.t = g_time;
    w.kind = kEvWorld;
    w.v[0] = float(nat::clockHours()) + float(nat::clockMinutes()) / 60.f;
    setEvBits(w, 1, nat::weather());
    g_writer.addEvent(w);
  }
}
std::vector<Tracked> g_tracked;

Tracked *find(const Entity &e) {
  for (auto &t : g_tracked)
    if (t.handle == e) return &t;
  return nullptr;
}

Tracked *track(const Entity &e, EntityKind kind, bool animal = false) {
  if (!e.valid() || !nat::exists(e)) return nullptr;
  if (Tracked *t = find(e)) return t;
  Tracked t;
  t.handle = e;
  t.kind = kind;
  t.animal = animal;
  if (kind != EntityKind::Vehicle) {
    t.poseState = pose::stateOf(e);
    t.poseSlot = t.poseState ? pose::watch(t.poseState) : -1;
  }
  t.id = g_writer.addEntity(kind, nat::model(e), 0);
  if (kind == EntityKind::Ped)
    if (ClipEntity *ce = g_writer.entity(t.id)) ce->what = uint8_t(kWhatKnown | (animal ? kWhatAnimal : 0));
  // Paint, livery and parts, as fitted when first seen (nat::modItems reads
  // the array the game hands back; RecordVehicleMods=0 turns it off).
  if (kind == EntityKind::Vehicle && paths::iniInt("RecordVehicleMods", 1) == 1) {
    std::vector<uint32_t> items = nat::modItems(e);
    if (!items.empty()) g_writer.setMods(t.id, items);
    static int s_logged = 0;
    if (s_logged < 4) {
      ++s_logged;
      game::log("recorder: vehicle %u has %zu mod items%s%08X", t.id, items.size(), items.empty() ? "" : ", first ",
                items.empty() ? 0u : items[0]);
    }
  }
  // What a ped wears (RecordPedLooks=0 turns it off).
  if (kind != EntityKind::Vehicle && paths::iniInt("RecordPedLooks", 1) == 1) {
    PedLook look;
    look.outfit = nat::equippedOutfit(e);
    look.items = nat::pedLook(e);
    if (!look.items.empty() || look.outfit) g_writer.setLook(t.id, look);
    t.lookItems = look.items.size();
    if (look.items.empty() && !animal) t.lookTries = 20; // clothes not loaded yet: sample() reads them again
    static int s_logged = 0;
    if (s_logged < 4) {
      ++s_logged;
      game::log("recorder: ped %u wears outfit %08X, %zu look items%s%016llX", t.id, look.outfit, look.items.size(),
                look.items.empty() ? "" : ", first ", look.items.empty() ? 0ull : (unsigned long long)look.items[0]);
    }
  }
  g_tracked.push_back(t);
  return &g_tracked.back();
}

// The nearest people and, counted apart, the nearest animals: a flock of birds
// took the places of the people in the street.
struct NearbyPed { Entity ped; bool animal; };
std::vector<NearbyPed> nearbyPeds(const Entity &player) {
  std::vector<NearbyPed> out;
  int people = 0, beasts = 0;
  for (const Entity &p : nat::nearbyPeds(player)) { // nearest first
    if (people >= g_maxPeds && beasts >= g_maxAnimals) break;
    if (!nat::exists(p)) continue;
    const Tracked *t = find(p);
    const bool animal = t ? t->animal : nat::isAnimal(p) || animals::isAnimal(nat::model(p));
    if (animal ? beasts >= g_maxAnimals : people >= g_maxPeds) continue;
    ++(animal ? beasts : people);
    out.push_back({p, animal});
  }
  return out;
}
std::vector<Entity> nearbyVehicles(const Entity &player) { return nat::nearbyVehicles(player, size_t(g_maxVehicles)); }

float dist(const Vector3 &a, const Vector3 &b) {
  float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
  return sqrtf(dx * dx + dy * dy + dz * dz);
}

// Now and then the game moves on two frames while telling us of one: every car
// then jumped ahead at once in the clip. How far the cars got, at the speed they
// were going, says how long it really was; clip time is moved on to match.
// As the weapon wheel opens and closes it is the other way round as well: the
// time told is too long, and everything crawled for a moment in the clip.
void catchUp() {
  std::vector<float> late;
  float since = 0.f; // clip time since the last sample
  for (Tracked &t : g_tracked) {
    if (t.kind != EntityKind::Vehicle || !nat::exists(t.handle)) continue;
    Vector3 p = nat::coords(t.handle), v = nat::velocity(t.handle);
    float speed = 0.5f * (sqrtf(v.x * v.x + v.y * v.y + v.z * v.z) +
                          sqrtf(t.lastVel.x * t.lastVel.x + t.lastVel.y * t.lastVel.y + t.lastVel.z * t.lastVel.z));
    float dt = g_time - t.lastT;
    if (t.haveLast && speed > 3.f && dt > 0.001f) {
      late.push_back(dist(p, t.lastPos) / speed - dt);
      since = fmaxf(since, dt);
    }
    t.haveLast = true;
    t.lastPos = p;
    t.lastVel = v;
    t.lastT = g_time;
  }
  if (late.empty()) return;
  std::sort(late.begin(), late.end());
  float by = late[late.size() / 2]; // the middle one: a single car set down elsewhere doesn't count
  if (fabsf(by) < 0.008f || by > 0.2f) return; // as it should be, or not a skipped frame
  if (by < 0.f) { // only when the cars agree: one braking hard or hitting something also gets less far
    if (late.size() < 3 || late[late.size() * 3 / 4] - late[late.size() / 4] > 0.006f) return;
    by = fmaxf(by, 0.004f - since); // clip time still moves on
    if (by >= 0.f) return;
  }
  g_time += by;
  ++g_hitches;
  for (Tracked &t : g_tracked) t.lastT = g_time;
}

// The game lists what is within some 50 m of a person, so cars showed up in the
// middle of the road. Others are asked too, a few at a time: the drivers and
// walkers farther out see the cars that are still on their way here.
void lookFurther(const Vector3 &ppos) {
  int live = 0;
  for (const Tracked &t : g_tracked) live += t.kind == EntityKind::Vehicle && t.lastT >= g_time - 0.5f;
  if (live >= g_maxVehicles * 2 || g_tracked.empty()) return;
  std::vector<Entity> found;
  int asked = 0;
  for (size_t step = 0; step < g_tracked.size() && asked < 3; ++step) {
    const Tracked &t = g_tracked[g_asker++ % g_tracked.size()];
    if (t.kind == EntityKind::Player || !nat::exists(t.handle)) continue;
    const float d = dist(nat::coords(t.handle), ppos);
    if (d < 20.f || d > g_carRadius) continue;
    Entity who = t.kind == EntityKind::Vehicle ? nat::pedInSeat(t.handle, -1) : t.handle;
    if (!who.valid() || !nat::exists(who)) continue;
    ++asked;
    for (const Entity &v : nat::nearbyVehicles(who)) found.push_back(v);
  }
  int added = 0;
  for (const Entity &v : found) {
    if (added >= 4 || live >= g_maxVehicles * 2) break; // the rest next time: noticing a car takes a while
    if (find(v) || !nat::exists(v) || dist(nat::coords(v), ppos) > g_carRadius) continue;
    if (track(v, EntityKind::Vehicle)) { ++added; ++live; ++g_further; }
  }
}

// The player's car's wheels: how fast each one spins, and whether it's a burnout.
void recordWheels(const Entity &car, bool always = true) {
  Tracked *t = find(car);
  if (!t || !g_recState) return;
  ClipEvent e;
  float spin[wheels::kMaxWheels];
  if (!wheels::read(car, spin)) return;
  if (!always) { // someone else's: only while a wheel slips, and a moment longer
    const float r = wheels::radius(car);
    const Vector3 v = nat::velocity(car);
    const float ground = sqrtf(v.x * v.x + v.y * v.y);
    float slip = 0.f;
    for (int i = 0; i < 4; ++i) slip = fmaxf(slip, fabsf(fabsf(spin[i]) * r - ground));
    if (r > 0.f && slip > 3.f) t->slipUntil = g_time + 0.3f;
    if (g_time > t->slipUntil) return;
  }
  e.t = g_time;
  e.entity = uint16_t(t->id);
  e.kind = kEvWheels;
  e.flags = nat::inBurnout(car) ? 1 : 0;
  for (int i = 0; i < wheels::kMaxWheels; ++i) e.v[i] = spin[i];
  g_writer.addEvent(e);
  wheels::Springs up;
  if (!wheels::readSprings(car, up)) return;
  e.kind = kEvSprings;
  e.flags = 0;
  for (int i = 0; i < wheels::kMaxWheels; ++i) setEvBits(e, i, wheels::packSpring(up.up[i]));
  g_writer.addEvent(e);
}

// Every tick: a bullet lands in the frame it was fired in, or a few later.
void pollImpacts() {
  for (Tracked &t : g_tracked) {
    if (t.kind == EntityKind::Vehicle || g_time > t.impactUntil || !nat::exists(t.handle)) continue;
    float at[3];
    if (!nat::lastImpact(t.handle, at) || memcmp(at, t.impact, sizeof(at)) == 0) continue;
    memcpy(t.impact, at, sizeof(at));
    ClipEvent e;
    e.t = g_time;
    e.entity = uint16_t(t.id);
    e.kind = kEvImpact;
    for (int i = 0; i < 3; ++i) e.v[i] = at[i];
    g_writer.addEvent(e);
    ++g_impacts;
  }
}

// Every tick: a small one is gone after a few frames.
void pollBlasts() {
  blasts::Blast list[16];
  const int n = blasts::poll(list, 16);
  if (!n) return;
  auto idOf = [](uint64_t object) {
    if (object)
      for (const Tracked &t : g_tracked)
        if (nat::exists(t.handle) && blasts::objectOf(t.handle) == object) return uint16_t(t.id);
    return blasts::kNobody;
  };
  for (int i = 0; i < n; ++i) {
    const blasts::Blast &b = list[i];
    const uint16_t what = idOf(b.what ? b.what : b.on), owner = idOf(b.owner);
    g_writer.addEvent(blasts::toEvent(b, g_time, what, owner));
    if (++g_blasts <= 40) // -1: not one of the clip's
      game::log("recorder: explosion type %u at %.1f, %.1f, %.1f (%.2f s), size %.2f, of %d by %d%s%s%s%s, effect %08X", b.type, b.pos[0],
                b.pos[1], b.pos[2], g_time, b.scale, what == blasts::kNobody ? -1 : int(what), owner == blasts::kNobody ? -1 : int(owner),
                b.air ? ", in the air" : "", b.directed ? ", directed" : "", b.depth > 0.f ? ", under water" : "", b.unseen ? ", unseen" : "", b.effect);
  }
}

// Between samples too: a shot shows for one frame only, and samples miss some.
void pollShots() {
  if (!g_recWeapons) return;
  for (Tracked &t : g_tracked)
    if (t.kind != EntityKind::Vehicle && t.haveState && (t.kind == EntityKind::Player || evBits(t.lastState, 0)) &&
        evBits(t.lastState, 0) != kUnarmed && nat::exists(t.handle))
      recordWeapon(t);
}

void sample() {
  Entity player = game::playerPed();
  Vector3 ppos = nat::coords(player);
  Entity pveh = game::playerVehicle();

  track(player, EntityKind::Player);
  if (pveh.valid()) track(pveh, EntityKind::Vehicle);
  for (const Entity &v : nearbyVehicles(player))
    if (dist(nat::coords(v), ppos) <= g_carRadius) track(v, EntityKind::Vehicle);
  for (const NearbyPed &p : nearbyPeds(player))
    if (dist(nat::coords(p.ped), ppos) <= g_radius) track(p.ped, EntityKind::Ped, p.animal);
  lookFurther(ppos);

  catchUp();
  std::vector<Sample> samples;
  std::vector<PoseFrame> poses;
  samples.reserve(g_tracked.size());
  poses.reserve(g_tracked.size());
  bool readLook = false; // at most one ped's clothes read again per sample: it takes a while
  for (Tracked &t : g_tracked) {
    if (!nat::exists(t.handle)) {
      // Gone (despawned): give its pose slot back for newer peds.
      if (t.poseSlot >= 0) pose::unwatch(t.poseSlot);
      t.poseSlot = -1;
      continue;
    }
    Sample s;
    s.entity = uint16_t(t.id);
    Vector3 p = nat::coords(t.handle), r = game::rotationDeg(t.handle), v = nat::velocity(t.handle);
    s.pos[0] = p.x; s.pos[1] = p.y; s.pos[2] = p.z;
    s.rot[0] = r.x; s.rot[1] = r.y; s.rot[2] = r.z;
    s.vel[0] = v.x; s.vel[1] = v.y; s.vel[2] = v.z;
    s.flags = kSampleVisible;
    if (vh::invoke<BOOL>(0x18AFB44582A4E077ull, t.handle)) s.flags |= kSampleDead; // IS_ENTITY_DEAD
    PoseFrame pose;
    if (t.kind == EntityKind::Vehicle) {
      // Steering: read from a driven car, else estimated from the yaw rate and speed.
      float speed = sqrtf(v.x * v.x + v.y * v.y);
      Vector3 rv = vh::invoke<Vector3>(0x9749C5EA51F1FB46ull, t.handle); // GET_ENTITY_ROTATION_VELOCITY
      s.steer = speed > 0.5f ? fmaxf(-1.f, fminf(1.f, rv.z * 2.5f / speed)) : 0.f;
      if (nat::pedInSeat(t.handle, -1).valid()) { // the native crashes on a car with no driver
        s.steer = nat::steeringAngle(t.handle);
        s.flags |= kSampleSteerRead;
      }
      if (nat::engineRunning(t.handle) || nat::pedInSeat(t.handle, -1).valid()) s.flags |= kSampleEngineOn;
      // Light groups (headlights, underglow, ...): read every 8th sample, carried between.
      if (t.lightTick-- <= 0) {
        t.lightTick = 7;
        uint32_t bits = 0;
        for (int i = 0; i < kLightGroupCount; ++i)
          if (nat::lightGroupOn(t.handle, kLightGroups[i])) bits |= 1u << i;
        if (bits != t.lightBits && t.id < 4)
          game::log("recorder: vehicle %u lights %06X", t.id, bits);
        t.lightBits = bits;
      }
      setSampleLights(s, t.lightBits);
      if (g_recState) recordVehicle(t);
    } else {
      if (g_recWeapons && !t.animal && !(s.flags & kSampleDead)) recordWeapon(t);
      if (t.lookTries > 0 && ++t.lookTick >= 10) {
        t.lookTick = 0;
        --t.lookTries;
        PedLook look;
        look.outfit = nat::equippedOutfit(t.handle);
        look.items = nat::pedLook(t.handle);
        if (!look.items.empty()) {
          g_writer.setLook(t.id, look);
          t.lookTries = 0;
          t.lookItems = look.items.size();
          ++g_lateLooks;
        }
      }
      // Read once at first sight, someone still being dressed was recorded half
      // naked: look again after about 1, 3 and 7 s, and keep the fullest.
      ++t.lookAge;
      if (!readLook && t.lookItems && !t.animal && (t.lookAge == 30 || t.lookAge == 90 || t.lookAge == 210)) {
        readLook = true;
        PedLook look;
        look.outfit = nat::equippedOutfit(t.handle);
        look.items = nat::pedLook(t.handle);
        if (look.items.size() > t.lookItems) {
          g_writer.setLook(t.id, look);
          t.lookItems = look.items.size();
          ++g_fuller;
        }
      } else if (readLook && (t.lookAge == 30 || t.lookAge == 90 || t.lookAge == 210)) {
        --t.lookAge; // its turn next sample
      }
      if (nat::inAnyVehicle(t.handle)) {
        s.flags |= kSampleInVehicle;
        Entity veh = t.handle == player ? pveh : nat::vehicleOf(t.handle);
        if (veh.valid()) {
          if (Tracked *tv = find(veh)) s.vehicle = uint16_t(tv->id);
          s.seat = -2;
          for (int seat = -1; seat < 8 && s.seat == -2; ++seat) // every seat, not just driver / front
            if (nat::pedInSeat(veh, seat) == t.handle) s.seat = int8_t(seat);
          if (s.seat == -2) s.seat = 0;
          // The game gives the vehicle's place for whoever is in it. Their own
          // is needed for climbing in and out (climb.h).
          Vector3 own = game::localToWorld(t.handle, game::vec(0, 0, 0));
          if (dist(own, p) < 12.f) {
            s.pos[0] = own.x; s.pos[1] = own.y; s.pos[2] = own.z;
            s.flags |= kSampleOwnPlace;
          }
        }
      }
      uint64_t frameNo = 0;
      // The game doesn't evaluate every skeleton every frame (the player's about
      // 6 frames in 10): a sample with no fresh pose keeps the latest one.
      if (t.poseSlot >= 0 && pose::latest(t.poseSlot, pose, &frameNo)) {
        if (ClipEntity *ce = g_writer.entity(t.id)) ce->poseBones = uint32_t(pose.bones.size());
        t.everPosed = true;
        if (pose.groups != t.groups && !pose.groups.empty()) {
          t.groups = pose.groups;
          g_writer.addLayout({g_time, t.id, pose.groups});
        }
        if (frameNo != t.lastPoseFrame) {
          t.lastPoseFrame = frameNo;
          t.staleSamples = 0;
        } else {
          ++t.staleSamples;
        }
      } else {
        pose.bones.clear();
        pose.sizes.clear();
        ++t.staleSamples;
      }
      if (face::recording() && !t.animal && t.poseSlot >= 0) {
        static face::Now s_face;
        if (face::latest(t.poseSlot, s_face)) g_writer.addFace(uint16_t(t.id), g_time, s_face);
      }
      // No new pose for half a second: the ped's pose state may not have
      // existed yet when it was first seen, or moved (vehicles, cutscenes,
      // the player's model swaps). Look it up again; the player first.
      int retryAfter = t.kind == EntityKind::Player ? 15 : 30;
      if (t.staleSamples >= retryAfter) {
        t.staleSamples = 0;
        uint64_t state = pose::stateOf(t.handle);
        if (state && state != t.poseState) {
          if (t.poseSlot >= 0) pose::unwatch(t.poseSlot);
          t.poseState = state;
          t.poseSlot = pose::watch(state);
          if (t.poseSlot < 0 && t.kind == EntityKind::Player) {
            // Slots full: the player outranks any passer-by.
            for (Tracked &o : g_tracked)
              if (o.kind == EntityKind::Ped && o.poseSlot >= 0) {
                pose::unwatch(o.poseSlot);
                o.poseSlot = -1;
                break;
              }
            t.poseSlot = pose::watch(state);
          }
        }
      }
    }
    t.lastSeen = g_time;
    samples.push_back(s);
    poses.push_back(std::move(pose));
  }
  g_writer.writeFrame(g_time, samples, poses);
  if (pveh.valid()) {
    g_playerCar = pveh;
    recordWheels(pveh);
  }
  for (size_t i = 0; i < g_tracked.size(); ++i) {
    const Tracked &t = g_tracked[i];
    if (t.kind == EntityKind::Vehicle && !(t.handle == pveh) && t.haveLast && t.lastT >= g_time - 0.1f && nat::exists(t.handle) &&
        dist(t.lastPos, ppos) < 60.f && nat::pedInSeat(t.handle, -1).valid())
      recordWheels(t.handle, false);
  }
  recordWorld();
}

void releaseTracked() {
  for (Tracked &t : g_tracked)
    if (t.poseSlot >= 0) pose::unwatch(t.poseSlot);
  g_tracked.clear();
}

bool togglePressed() {
  if (binds::keyPressed(binds::Act::Record)) return true;
  // Controller: hold the combo for g_padHoldMs; fires once per hold.
  bool held = binds::padDown(binds::Act::Record);
  double now = game::now();
  if (!held) {
    g_padHeldSince = -1;
    g_padLatched = false;
    return false;
  }
  if (g_padHeldSince < 0) g_padHeldSince = now;
  if (!g_padLatched && (now - g_padHeldSince) * 1000.0 >= g_padHoldMs) {
    g_padLatched = true;
    return true;
  }
  return false;
}

} // namespace

void init() {
  g_padHoldMs = paths::iniInt("RecordPadHoldMs", 600);
  g_rate = paths::iniFloat("RecordRate", 30.0f);
  if (g_rate < 5) g_rate = 5;
  if (g_rate > 60) g_rate = 60;
  g_radius = paths::iniFloat("RecordRadius", 60.0f);
  g_carRadius = paths::iniFloat("RecordVehicleRadius", 150.0f);
  g_maxPeds = paths::iniInt("RecordPeds", 24);
  g_maxAnimals = paths::iniInt("RecordAnimals", 16);
  g_maxVehicles = paths::iniInt("RecordVehicles", 40);
  g_recState = paths::iniInt("RecordVehicleState", 1) == 1;
  g_recWeapons = paths::iniInt("RecordWeapons", 1) == 1;
  g_recCamera = paths::iniInt("RecordGameCamera", 1) == 1;
  g_recSound = paths::iniInt("RecordSound", 1) == 1;
  pose::install();
}

// The radio is part of the sound the game plays, so it can't be taken out of a
// clip afterwards. With RadioPerClip=1 it is off while one records, and what it
// played is noted beside the clip, for the editor to put back.
Entity g_radioCar{};
void quietRadio() {
  static ULONGLONG s_next = 0;
  if (GetTickCount64() < s_next) return;
  s_next = GetTickCount64() + 250; // the game may turn it on again, or the car change
  const Entity car = game::playerVehicle();
  if (!nat::exists(car) || !nat::radioOn(car)) return;
  radio::Moment m;
  if (!g_radioWas.station && radio::playing(car, m)) {
    m.from = g_time;
    g_radioWas = m;
    game::log("recorder: the radio was on: %s (%08X), song %08X \"%s\", %.1f s into %.1f s", radio::nameOf(m.station).c_str(), m.station,
              m.song, radio::textOf(m.song).c_str(), m.at, m.length);
  }
  nat::radio(car, false);
  if (!(car == g_radioCar)) game::log("recorder: the car's radio is off while recording");
  g_radioCar = car;
}

bool recording() { return g_recording; }
float elapsed() { return g_time; }
std::string lastSaved() { return g_lastSaved; }

std::string keyName(bool pad) {
  return lang::tr(pad && binds::hasPad(binds::Act::Record) ? binds::padLabel(binds::Act::Record) : binds::keyLabel(binds::Act::Record), "key");
}
std::string keyName() {
  if (!binds::hasPad(binds::Act::Record)) return keyName(false);
  return lang::trf("{key} / hold {buttons}", {{"key", keyName(false)}, {"buttons", keyName(true)}}, "key");
}

void start() {
  if (g_recording) return;
  Entity player = game::playerPed();
  if (!nat::exists(player)) return;
  time_t now = time(nullptr);
  tm lt{};
  localtime_s(&lt, &now);
  char file[64];
  strftime(file, sizeof(file), "Clip_%Y%m%d_%H%M%S", &lt);
  g_path = clipFolder() + "\\" + file + ".veclip";

  ClipHeader h;
  h.sampleRate = g_rate;
  h.weather = nat::weather();
  h.hour = uint8_t(nat::clockHours());
  h.minute = uint8_t(nat::clockMinutes());
  Vector3 p = nat::coords(player);
  h.origin[0] = p.x; h.origin[1] = p.y; h.origin[2] = p.z;
  snprintf(h.character, sizeof(h.character), "%016llX", (unsigned long long)nat::model(player));
  if (!g_writer.open(g_path, h)) {
    gameui::notice("Vice Editor", lang::tr("Couldn't create the clip file", "game").c_str());
    return;
  }
  if (thumbs::enabled()) capture::install(); // now, not half a second in: the first time takes a moment
  g_pictured = false;
  g_recording = true;
  g_time = 0;
  g_nextSample = 0;
  g_nextWorld = 0;
  releaseTracked();
  g_radioCar = Entity{};
  g_noRadio = paths::iniInt("RadioPerClip", 1) == 1; // the main menu changes it
  g_radioWas = radio::Moment();
  if (g_noRadio) quietRadio();
  blasts::start();
  if (g_recSound) sound::startRecording();
  game::log("recording to %s", g_path.c_str());
}

void stop() {
  if (!g_recording) return;
  g_recording = false;
  if (nat::exists(g_radioCar)) nat::radio(g_radioCar, true);
  g_radioCar = Entity{};
  gameui::promptUpdate(false);
  uint32_t frames = g_writer.frames();
  int peds = 0, posed = 0, beasts = 0;
  bool playerPosed = false;
  for (const Tracked &t : g_tracked)
    if (t.kind != EntityKind::Vehicle) {
      ++peds;
      beasts += t.animal;
      posed += t.everPosed;
      if (t.kind == EntityKind::Player) playerPosed = t.everPosed;
    }
  for (const Tracked &t : g_tracked)
    if (t.kind == EntityKind::Player)
      game::log("recorder: player pose state %016llX, slot %d, pass saw it %llu times", (unsigned long long)t.poseState,
                t.poseSlot, (unsigned long long)pose::seen(t.poseSlot));
  game::log("recorder: poses for %d of %d peds (player %s); %s", posed, peds, playerPosed ? "yes" : "NO",
            pose::describe().c_str());
  int bare = 0;
  for (const Tracked &t : g_tracked) bare += t.kind != EntityKind::Vehicle && t.lookTries > 0;
  bool ok = g_writer.close(g_time);
  releaseTracked();
  if (!ok || frames < 2) {
    sound::dropRecording();
    DeleteFileA(g_path.c_str());
    if (g_pictured) DeleteFileA(thumbs::fileFor(g_path).c_str());
    gameui::notice("Vice Editor", lang::tr(ok ? "Clip too short, not saved" : "The clip couldn't be written", "game").c_str());
    return;
  }
  g_lastSaved = g_path;
  sound::stopRecording(g_path, g_time);
  if (g_radioWas.station && !radio::write(g_path, g_radioWas)) game::log("recorder: the clip's radio couldn't be noted");
  if (g_hitches) game::log("recorder: %d samples came after a skipped game frame; their time was put right", g_hitches);
  g_hitches = 0;
  char took[16];
  snprintf(took, sizeof(took), "%.1f", g_time);
  gameui::notice("Vice Editor", lang::trf("Clip saved, {seconds} seconds", {{"seconds", took}}, "game").c_str());
  game::log("recorder: clothes read late for %d peds, fuller the second time for %d, never for %d", g_lateLooks,
            g_fuller, bare);
  game::log("recorder: %d people, %d animals", peds - beasts, beasts);
  game::log("recorder: %d cars noticed from farther off", g_further);
  game::log("recorder: %d bullets seen to land", g_impacts);
  game::log("recorder: %d explosions", g_blasts);
  if (face::recording()) {
    size_t moving = 0;
    for (const face::Track &k : g_writer.faceTracks()) moving += k.t.size() > 2;
    game::log("recorder: %zu faces recorded, %zu of them moving; %s", g_writer.faceTracks().size(), moving, face::describe().c_str());
  }
  g_lateLooks = g_fuller = g_further = g_impacts = g_blasts = 0;
  game::log("clip saved: %s, %u frames, %.2f s", g_path.c_str(), frames, g_time);
}

void tick() {
  thumbs::tick();
  if (togglePressed()) {
    if (g_recording) stop();
    else start();
  }
  if (!g_recording) return;
  if (!nat::exists(game::playerPed())) {
    stop();
    return;
  }
  // Game time: when the weapon wheel slows the game, the clip still moves at full speed.
  float dt = game::tickDt();
  g_time += dt;
  sound::mark(g_time);
  if (g_noRadio) quietRadio();
  if (g_time + 1e-4f >= g_nextSample) {
    sample();
    g_nextSample += 1.0f / g_rate;
    if (g_nextSample < g_time) g_nextSample = g_time + 1.0f / g_rate; // fell behind: don't burst
  } else {
    pollShots();
  }
  pollImpacts();
  pollBlasts();
  if (!g_pictured && g_time >= 0.5f) {
    g_pictured = true;
    thumbs::ask(g_path);
  }
  gameui::promptUpdate(true);
  gameui::recordingBadge(g_time); // the drawn fallback / running time next to the prompt
}

} // namespace ve::recorder
