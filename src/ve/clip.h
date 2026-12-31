// ViceEditor - recorded clips (.veclip).
//
// GTA VI has no replay system (docs/camera-replay/replay-remnants.md), so a clip
// is ViceEditor's own record of the scene: every tick, the transform of each
// tracked entity (the player, their vehicle, nearby peds and vehicles), vehicle
// state, and the full local skeleton pose of each ped, read from the game's FK
// pass (posehook.h). Playback re-stages the scene from it (replay.h).
//
// File layout (little endian):
//   ClipHeader
//   frames: repeated { u32 bytes; f32 t; u16 count; u16 pad; Sample[count] }
//           each Sample may be followed by its pose block (Sample::poseBones > 0)
//           optional, after the samples: 'SIZ1', then per pose the bones' sizes
//             { u16 sample; u16 bones; u8 fullSize[(bones + 7) / 8] (a bit each); u16 n;
//               { u16 bone; PoseSize }[n] }; a bone in neither is at rest
//   ClipEntity[header.entityCount] at header.entityTableOffset (written on stop)
//   optional, after the table: 'VMD1' u32 count, then per vehicle
//     { u32 entity; u32 n; u32 modItem[n] }   (fitted mod items: paint, parts)
//   optional, after that: 'PLK1' u32 count, then per ped
//     { u32 entity; u32 outfit; u32 n; u64 item[n] } (look: outfit, item/variant pairs)
//   optional, after that: 'EVT1' u32 count, ClipEvent[count]
//   optional, after that: 'PLY1' u32 count, then per change of a ped's skeleton
//     { f32 t; u32 entity; u32 n; PoseGroup[n] }
#pragma once
#include <cstdint>
#include <string>
#include "facedata.h"
#include <cstring>
#include <vector>

namespace ve {

constexpr uint32_t kClipMagic = 0x4C434556; // 'VECL'
constexpr uint32_t kClipVersion = 1;
constexpr uint32_t kUnarmed = 0x5595784F; // what the game reports for empty hands
constexpr uint32_t kMaxPoseBones = 2048; // story characters carry far more (face) bones than passers-by

enum class EntityKind : uint8_t { Player = 0, Ped = 1, Vehicle = 2 };

#pragma pack(push, 1)
struct ClipHeader {
  uint32_t magic = kClipMagic;
  uint32_t version = kClipVersion;
  float sampleRate = 30.0f;     // samples per second of game time
  uint32_t frameCount = 0;
  uint32_t entityCount = 0;
  uint64_t entityTableOffset = 0;
  int64_t createdUnix = 0;
  float duration = 0;            // seconds of game time
  uint32_t weather = 0;          // weather hash at the start
  uint8_t hour = 12, minute = 0, pad0 = 0, pad1 = 0;
  float origin[3] = {0, 0, 0};   // the player's position at the start
  char character[32] = {};       // free text (e.g. model hash) for the clip list
  // reserved[0] bit 0: looks hold clothes. Without it they hold only the body
  // (the recorder used the wrong native until 12-22).
  uint8_t reserved[64] = {};
  bool looksHaveClothes() const { return reserved[0] & 1; }
};

struct ClipEntity {
  uint32_t id = 0;               // index used by samples
  uint8_t kind = 0;              // EntityKind
  uint8_t what = 0;              // peds: kWhatKnown, kWhatAnimal (clips before 0.1.4: 0, see animals.h)
  uint8_t pad[2] = {};
  uint64_t model = 0;            // 64-bit model hash (GET_ENTITY_MODEL)
  uint32_t firstFrame = 0, lastFrame = 0;
  uint32_t poseBones = 0;        // bones in this ped's pose block (0 = none)
};

constexpr uint8_t kWhatKnown = 1, kWhatAnimal = 2; // ClipEntity::what

enum SampleFlags : uint16_t {
  kSampleVisible = 1,
  kSampleInVehicle = 2,
  kSampleEngineOn = 4,
  kSampleLightsOn = 8,
  kSampleDead = 16,
  kSampleSteerRead = 64,   // vehicles: steer is the wheel's own value, not an estimate
  kSampleOwnPlace = 128,   // people in a vehicle: pos is their own, not the vehicle's
  kSampleLightGroups = 32, // vehicles: pad2 | pad << 16 hold the light groups (lights::kGroups order)
};

// Vehicle light groups (VISE re-deep/vehicle-paints-cosmetics section 5.2):
// headlights, full beam, DRL/parking, cabin, brake, indicators, taxi, and the
// rest (reverse, fog, aux, underbody/neon among them). One bit each in a
// vehicle sample, read with _GET_LIGHTS_STATE and set back with _SET_LIGHTS_STATE.
constexpr uint32_t kLightGroups[] = {
    0xC6A2C4F2u, 0xE3A0BAC9u, 0x3EDD8F5Cu, 0xBD3F844Bu, 0x6D5BC0DCu, 0xE91D4563u, 0xF9C8D7FCu,
    0x5D24F2B3u, 0x45497C0Du, 0x82C20DEFu, 0x964DEABDu, 0x557DF5F6u, 0x6AD8E078u, 0xC933E605u,
    0x9A7EC23Cu, 0x7D431096u, 0x46772250u, 0x2A4E5201u, 0xA9C5BA9Eu, 0xE8752627u, 0x3C4FC2DAu};
constexpr int kLightGroupCount = int(sizeof(kLightGroups) / sizeof(kLightGroups[0]));

struct Sample {
  uint16_t entity = 0;           // ClipEntity::id
  uint16_t flags = 0;            // SampleFlags
  float pos[3] = {0, 0, 0};
  float rot[3] = {0, 0, 0};      // degrees: pitch, roll, yaw (game order 2)
  float vel[3] = {0, 0, 0};      // world m/s
  uint16_t vehicle = 0xFFFF;     // entity id of the vehicle a ped sits in
  int8_t seat = -2;              // -1 driver
  uint8_t pad = 0;
  float steer = 0;               // vehicles: steering bias -1..1 (estimated)
  uint16_t poseBones = 0;        // > 0: a pose block of this many bones follows
  uint16_t pad2 = 0;
};

// One bone of a pose block: the bone's local rotation (quaternion, x y z w,
// int16 / 32767) and local translation (metres; NaN in x = not animated).
inline uint32_t sampleLights(const Sample &s) { return uint32_t(s.pad2) | (uint32_t(s.pad) << 16); }
inline void setSampleLights(Sample &s, uint32_t bits) {
  s.pad2 = uint16_t(bits & 0xFFFF);
  s.pad = uint8_t((bits >> 16) & 0xFF);
  s.flags |= kSampleLightGroups;
}

// Things that change during a clip but aren't per-sample: the game's camera,
// clock and weather, a car's doors / damage / steering, what a ped holds.
// Stored after the entity table in an EVT1 block; sorted by time per track.
enum EventKind : uint8_t {
  kEvCamera = 1,  // entity 0xFFFF; v: pos xyz, rot xyz (deg, order 2), fov
  kEvWorld = 2,   // entity 0xFFFF; v0 = hour + minute / 60, v1 = weather hash (bits)
  kEvVehicle = 3, // v0 steer -1..1 (flags & 1 = read), v1 dirt 0..1, v2..v3 door angles (u8 x 8),
                  // v4 bits: windows broken | tyres burst << 8 | doors off << 16 | siren << 24
  kEvWeapon = 4,  // v0 weapon hash (bits); flags & 1 = shooting
  kEvWheels = 5,  // the player's car: v0..v5 each wheel's spin (rad/s); flags & 1 = doing a burnout
  kEvSprings = 7, // with kEvWheels: v0..v5 how far each wheel is pushed up (two u16, 1 = 2 m: see wheels.h)
  kEvImpact = 6,  // entity: who fired; v0..v2 where the bullet landed
  kEvExplosion = 8, // entity: what blew up; v0..v2 where, v3 its size, v4 bits: type | layout << 8 | who did it << 16,
                  // v5 bits: effect, v6 depth under water or, for a directed one, its direction (see blasts.h)
};
struct ClipEvent {
  float t = 0;
  uint16_t entity = 0xFFFF;
  uint8_t kind = 0;
  uint8_t flags = 0;
  float v[7] = {0, 0, 0, 0, 0, 0, 0};
};
static_assert(sizeof(ClipEvent) == 36, "clip event layout");
inline uint32_t evBits(const ClipEvent &e, int i) {
  uint32_t u;
  memcpy(&u, &e.v[i], 4);
  return u;
}
inline void setEvBits(ClipEvent &e, int i, uint32_t u) { memcpy(&e.v[i], &u, 4); }
inline uint8_t evDoor(const ClipEvent &e, int d) { return reinterpret_cast<const uint8_t *>(&e.v[2])[d]; }
inline void setEvDoor(ClipEvent &e, int d, uint8_t a) { reinterpret_cast<uint8_t *>(&e.v[2])[d] = a; }

struct PoseBone {
  int16_t q[4];
  float t[3];
};
// The same bone's size, 1 = 4096 (muscles and clothes swell and shrink a little).
struct PoseSize {
  int16_t s[3];
};
#pragma pack(pop)

constexpr int16_t kSizeOne = 4096, kSizeAtRest = 0x7FFF; // at rest: the skeleton's own
// Only in memory (detail.h): this bone keeps what the game gives the stand-in.
// A position says so by being infinite.
constexpr int16_t kLiveQ = -32768, kLiveSize = -32768;
inline int16_t packSize(float v) {
  const float f = v * 4096.f;
  return !(f > -32766.f) ? int16_t(-32766) : (f < 32766.f ? int16_t(f < 0 ? f - 0.5f : f + 0.5f) : int16_t(32766));
}
inline float unpackSize(int16_t v) { return float(v) / 4096.f; }

// A run of a pose's bones: the body, the face, one garment... (see posematch.h)
struct PoseGroup {
  uint32_t key = 0;   // hash of its bones' rest pose
  uint32_t bones = 0;
  bool operator==(const PoseGroup &o) const { return key == o.key && bones == o.bones; }
};

struct PoseFrame {
  std::vector<PoseBone> bones;
  std::vector<PoseSize> sizes;   // one per bone, or empty: not known (clips from before 12-23)
  std::vector<PoseGroup> groups; // empty: not known (clips from before 12-22)
};

// How a ped's skeleton was put together from time t on.
struct PoseLayout {
  float t = 0;
  uint32_t entity = 0;
  std::vector<PoseGroup> groups;
};

struct ClipFrame {
  float t = 0;
  std::vector<Sample> samples;
  std::vector<PoseFrame> poses; // poses[i] belongs to samples[i] (empty if none)
};

// What a ped wore: the model outfit it had on and its whole look as
// { u32 item, u32 variant } pairs (variant in the high half).
struct PedLook {
  uint32_t outfit = 0;
  std::vector<uint64_t> items;
};

// A clip loaded for the editor.
struct Clip {
  std::string path, name;
  ClipHeader header;
  std::vector<ClipEntity> entities;
  std::vector<ClipFrame> frames;
  std::vector<std::vector<uint32_t>> mods; // per entity id: fitted vehicle mod items
  std::vector<PedLook> looks;              // per entity id: what a ped wore
  std::vector<ClipEvent> events;           // EVT1, in time order
  std::vector<PoseLayout> layouts;         // PLY1, in time order
  std::vector<face::Track> faces;          // FAC1 (RecordFaces)
  bool loaded = false;

  // The latest event of this kind / entity at or before t (null if none).
  const ClipEvent *eventAt(uint8_t kind, uint16_t entity, float t) const;
  // The next event of this kind / entity after t (null if none).
  const ClipEvent *eventAfter(uint8_t kind, uint16_t entity, float t) const;
  // How this ped's skeleton was put together at t (null: not recorded).
  const PoseLayout *layoutAt(uint32_t entity, float t) const;
  // The game's camera as recorded, blended between events. False when the clip has none.
  bool cameraAt(float t, float pos[3], float rot[3], float &fov) const;
  void indexEvents(); // builds m_tracks; called by loadClip

private:
  std::vector<std::pair<uint32_t, std::vector<uint32_t>>> m_tracks; // (kind << 16 | entity) -> event indices
  const std::vector<uint32_t> *track(uint8_t kind, uint16_t entity) const;
public:

  float duration() const { return header.duration; }
  // The time nearest t at which this entity was recorded: t itself when it was there. False if it never was.
  bool nearestTime(uint32_t entity, float t, float &out) const;
  // Frame index at or before t (clamped).
  size_t frameAt(float t) const;
};

// Writer used by the recorder: streams frames to disk as they come.
class ClipWriter {
public:
  bool open(const std::string &path, const ClipHeader &h);
  uint32_t addEntity(EntityKind kind, uint64_t model, uint32_t poseBones);
  ClipEntity *entity(uint32_t id) { return id < m_entities.size() ? &m_entities[id] : nullptr; }
  void writeFrame(float t, const std::vector<Sample> &samples, const std::vector<PoseFrame> &poses);
  void setMods(uint32_t id, const std::vector<uint32_t> &items);
  void setLook(uint32_t id, const PedLook &look);
  void addEvent(const ClipEvent &e) { m_events.push_back(e); }
  void addLayout(PoseLayout l) { m_layouts.push_back(std::move(l)); }
  void addFace(uint16_t entity, float t, const face::Now &now) { m_faces.add(entity, t, now); }
  const std::vector<face::Track> &faceTracks() const { return m_faces.tracks(); }
  bool close(float duration); // writes the entity table, patches the header
  bool isOpen() const { return m_file != nullptr; }
  uint32_t frames() const { return m_header.frameCount; }

private:
  void *m_file = nullptr; // FILE*
  ClipHeader m_header;
  std::vector<ClipEntity> m_entities;
  std::vector<std::vector<uint32_t>> m_mods;
  std::vector<PedLook> m_looks;
  std::vector<ClipEvent> m_events;
  std::vector<PoseLayout> m_layouts;
  face::Recorder m_faces;
  std::vector<uint8_t> m_buf;
};

bool loadClip(const std::string &path, Clip &out, bool headerOnly = false);
// Clips in the clip folder, newest first (headers only).
std::vector<Clip> listClips();
std::string clipFolder();    // <mod folder>\ViceEditor\Clips
bool deleteClip(const std::string &path);
bool renameClip(const std::string &path, const std::string &newName);

// Pose block helpers.
inline int16_t packUnit(float v) {
  v = v < -1 ? -1 : (v > 1 ? 1 : v);
  return int16_t(v * 32767.0f);
}
inline float unpackUnit(int16_t v) { return float(v) / 32767.0f; }

} // namespace ve
