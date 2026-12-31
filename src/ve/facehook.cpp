// ViceEditor - reading and writing faces in the game (see facehook.h).
#include "facehook.h"
#include "gameabi.h"
#include "seh.h"
#include "facetrack.h"
#include "game.h"
#include "paths.h"
#include "posehook.h"
#include "vise.h"

#include <windows.h>

#include <atomic>
#include <cstdio>
#include <cstring>

const vise_host_api_v1 *viseHost();

namespace ve::face {
namespace {

using facetrack::kMax;
static_assert(kMax == kMostIds, "a face fits");

// The job around the pose pass: +0x28 frame, +0x30 pose state, +0x40 component + 0xB0.
constexpr uint64_t kPoseJobRva = 0x048AB3F0u;
constexpr uint8_t kPoseJobBytes[16] = {0x41, 0x57, 0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x30, 0x48, 0x8B, 0x41, 0x40, 0x48};
using PoseJobFn = uint64_t (GAME_ABI *)(uint8_t *job);
PoseJobFn g_poseJob = nullptr;
vise_handle_t g_poseJobHook{};
// The step that shapes a close-up face from its frame, just before it is drawn (one call per
// set of shapes): the thing whose face it is, and the frame {numbers, layout}; no frame: at rest.
constexpr uint64_t kShapeRva = 0x0001C990u;
constexpr uint8_t kShapeBytes[16] = {0x55, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x53, 0x48, 0x81, 0xEC, 0xE8};
using ShapeFn = uint64_t (GAME_ABI *)(uint64_t, const uint8_t *thing, const uint8_t *frame, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
ShapeFn g_shape = nullptr;
vise_handle_t g_shapeHook{};
enum Step { Cloth = 0, Pose = 1, Shape = 2, kSteps = 3 };
std::atomic<bool> g_poseStep{false}, g_shapeStep{false}, g_fault[kSteps]{}; // a step that met bad memory is left alone
std::atomic<void (*)(uint8_t *)> g_tap{nullptr};
std::atomic<int> g_bound{0};
std::atomic<uint32_t> g_read[kSteps]{}, g_written[kSteps]{}, g_missed{0}, g_noFrame{0};

constexpr uint16_t kNone = 0xFFFF;

struct Slot {
  std::atomic<uint64_t> state{0};
  std::atomic_flag busy = ATOMIC_FLAG_INIT;
  bool drive = false;
  // The frame's own layout in each step, and where its numbers are in v.
  uint64_t signature[kSteps] = {};
  bool known[kSteps] = {};
  size_t count[kSteps] = {};
  facetrack::Track tracks[kSteps][kMax];
  uint16_t from[kSteps][kMax] = {}; // drive: kNone = not in the recording
  // The face: as read, or to be written.
  size_t ids = 0;
  Id id[kMax];
  uint16_t v[kMax * 2] = {};
  uint32_t serial = 0; // counts the reads
  uint32_t taken = 0;
  int close = 0; // the next few pose steps have less to say: the face was just read where it is shaped
};
Slot g_slots[pose::kSlots];

int g_where = 7; // FaceStep

// Held for microseconds at a time. False: someone died holding it, or is very slow.
bool take(Slot &s) {
  for (int i = 0; i < 20000; ++i) {
    if (!s.busy.test_and_set(std::memory_order_acquire)) return true;
    YieldProcessor();
  }
  g_missed.fetch_add(1, std::memory_order_relaxed);
  return false;
}
void give(Slot &s) { s.busy.clear(std::memory_order_release); }

void mapTo(Slot &s, int step) {
  for (size_t i = 0; i < s.count[step]; ++i) {
    const facetrack::Track &k = s.tracks[step][i];
    s.from[step][i] = kNone;
    size_t at = 0;
    for (size_t j = 0; j < s.ids; at += s.id[j].floats, ++j)
      if (s.id[j].id == k.id && s.id[j].second == k.second && s.id[j].floats == k.floats) { s.from[step][i] = uint16_t(at); break; }
  }
}

// SEH-only body: no destructors in here. The slot is taken.
void atFrame(Slot &s, float *frame, const uint8_t *layout, int step) {
  VE_TRY {
    const uint64_t sig = facetrack::signature(layout);
    if (!s.known[step] || sig != s.signature[step]) {
      s.count[step] = facetrack::find(layout, s.tracks[step]);
      s.signature[step] = sig;
      s.known[step] = true;
      if (s.drive) mapTo(s, step);
    }
    const size_t n = s.count[step];
    if (!n) return;
    if (!s.drive) {
      if (step == Cloth && g_poseStep.load(std::memory_order_relaxed)) return; // the later step has the last word
      if (step == Shape) s.close = 8;
      else if (s.close > 0) { --s.close; return; }
      size_t at = 0;
      for (size_t i = 0; i < n; ++i) {
        const facetrack::Track &k = s.tracks[step][i];
        s.id[i].id = k.id;
        s.id[i].second = k.second;
        s.id[i].floats = k.floats;
        for (int f = 0; f < k.floats; ++f) s.v[at++] = pack(frame[k.at + f]);
      }
      s.ids = n;
      ++s.serial;
      g_read[step].fetch_add(1, std::memory_order_relaxed);
      return;
    }
    if (!s.ids || !(g_where >> step & 1)) return;
    for (size_t i = 0; i < n; ++i) {
      if (s.from[step][i] == kNone) continue; // not recorded: the stand-in's own
      const facetrack::Track &k = s.tracks[step][i];
      for (int f = 0; f < k.floats; ++f) {
        const float v = unpack(s.v[s.from[step][i] + f]); // at rest: all ones, as the game has it
        memcpy(frame + k.at + f, &v, 4);
      }
    }
    g_written[step].fetch_add(1, std::memory_order_relaxed);
  } VE_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
    g_fault[step].store(true);
  }
}

void atState(uint64_t state, float *frame, const uint8_t *layout, int step) {
  for (Slot &s : g_slots) {
    if (s.state.load(std::memory_order_acquire) != state) continue;
    if (!take(s)) return;
    if (s.state.load(std::memory_order_acquire) == state) atFrame(s, frame, layout, step);
    give(s);
    return;
  }
}

template <class T> T at(const uint8_t *p, size_t off) { return *reinterpret_cast<const T *>(p + off); }

struct Found { uint64_t state; float *frame; const uint8_t *layout; };
bool fromCloth(const uint8_t *job, Found *o) {
  VE_TRY {
    o->frame = at<float *>(job, 0x28);
    o->layout = at<const uint8_t *>(job, 0x30);
    const uint8_t *component = at<const uint8_t *>(job, 0x38);
    const uint8_t *a = component ? at<const uint8_t *>(component, 0x98) : nullptr;
    const uint8_t *b = a ? at<const uint8_t *>(a, 0x80) : nullptr;
    o->state = b ? at<uint64_t>(b, 0x40) : 0;
    return o->frame && o->layout && o->state;
  } VE_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
    g_fault[Cloth].store(true);
    return false;
  }
}
bool fromPose(const uint8_t *job, Found *o) {
  VE_TRY {
    o->frame = at<float *>(job, 0x28);
    o->state = at<uint64_t>(job, 0x30);
    const uint8_t *inside = at<const uint8_t *>(job, 0x40);
    if (!o->frame || !o->state || !inside) return false;
    bool ours = false;
    for (const Slot &s : g_slots) ours = ours || s.state.load(std::memory_order_relaxed) == o->state;
    if (!ours) return false;
    const uint8_t *component = inside - 0xB0; // sure it is one: it leads to the same pose state
    const uint8_t *a = at<const uint8_t *>(component, 0x98), *b = a ? at<const uint8_t *>(a, 0x80) : nullptr;
    o->layout = component + 8;
    return b && at<uint64_t>(b, 0x40) == o->state;
  } VE_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
    g_fault[Pose].store(true);
    return false;
  }
}

GAME_ABI uint64_t poseJobDetour(uint8_t *job) {
  if (auto tap = g_tap.load(std::memory_order_acquire); tap && job) tap(job);
  if (job && g_bound.load(std::memory_order_acquire) > 0 && !g_fault[Pose].load(std::memory_order_relaxed)) {
    Found o{};
    if (fromPose(job, &o)) atState(o.state, o.frame, o.layout, Pose);
  }
  return g_poseJob(job);
}

bool fromShape(const uint8_t *thing, const uint8_t *frame, Found *o) {
  VE_TRY {
    const uint8_t *b = thing ? at<const uint8_t *>(thing, 0x80) : nullptr;
    o->state = b ? at<uint64_t>(b, 0x40) : 0;
    if (!o->state) return false;
    bool ours = false;
    for (const Slot &s : g_slots) ours = ours || s.state.load(std::memory_order_relaxed) == o->state;
    if (!ours) return false;
    if (!frame) {
      g_noFrame.fetch_add(1, std::memory_order_relaxed);
      return false;
    }
    o->frame = at<float *>(frame, 0);
    o->layout = at<const uint8_t *>(frame, 8);
    return o->frame && o->layout;
  } VE_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
    g_fault[Shape].store(true);
    return false;
  }
}
GAME_ABI uint64_t shapeDetour(uint64_t a, const uint8_t *thing, const uint8_t *frame, uint64_t d, uint64_t e, uint64_t f, uint64_t g, uint64_t h) {
  if (g_bound.load(std::memory_order_acquire) > 0 && !g_fault[Shape].load(std::memory_order_relaxed)) {
    Found o{};
    if (fromShape(thing, frame, &o)) atState(o.state, o.frame, o.layout, Shape);
  }
  return g_shape(a, thing, frame, d, e, f, g, h);
}

bool same(uintptr_t where, const uint8_t *bytes, size_t n) {
  VE_TRY {
    return memcmp(reinterpret_cast<const void *>(where), bytes, n) == 0;
  } VE_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

} // namespace

bool recording() {
  static const bool on = paths::iniInt("RecordFaces", 1) == 1;
  return on;
}
bool playing() {
  static const bool on = paths::iniInt("PlayFaces", 1) == 1;
  return on;
}

static bool hook(uint64_t rva, const uint8_t (&bytes)[16], void *detour, void **original, vise_handle_t *handle, const char *what) {
  const vise_host_api_v1 *host = viseHost();
  const uintptr_t base = reinterpret_cast<uintptr_t>(getGameBase());
  if (!canHook(host) || !base || !same(base + rva, bytes, 16)) {
    game::log("faces: the %s step isn't where it should be; the others are used", what);
    return false;
  }
  vise_hook_desc_v1 d{};
  d.size = sizeof(d);
  d.target_rva = rva;
  d.detour = detour;
  d.original = original;
  d.expected = bytes;
  d.expected_len = sizeof(bytes);
  const vise_status_t st = placeHook(host, &d, handle);
  game::log("faces: %s step %s", what, st == VISE_OK ? "hooked" : vise_status_name(st));
  return st == VISE_OK;
}
bool installPoseStep() {
  static bool s_tried = false;
  if (s_tried) return g_poseStep;
  s_tried = true;
  g_where = paths::iniInt("FaceStep", 7) & 7;
  g_poseStep = hook(kPoseJobRva, kPoseJobBytes, reinterpret_cast<void *>(&poseJobDetour), reinterpret_cast<void **>(&g_poseJob), &g_poseJobHook, "pose");
  g_shapeStep = hook(kShapeRva, kShapeBytes, reinterpret_cast<void *>(&shapeDetour), reinterpret_cast<void **>(&g_shape), &g_shapeHook, "shape");
  return g_poseStep;
}
void tapPose(void (*tap)(uint8_t *job)) { g_tap.store(tap, std::memory_order_release); }

void onCloth(uint8_t *job) {
  if (!g_bound.load(std::memory_order_acquire) || g_fault[Cloth].load(std::memory_order_relaxed)) return;
  Found o{};
  if (fromCloth(job, &o)) atState(o.state, o.frame, o.layout, Cloth);
}

void bind(int slot, uint64_t state, bool drive) {
  if (slot < 0 || slot >= pose::kSlots || !state || !(drive ? playing() : recording())) return;
  installPoseStep();
  Slot &s = g_slots[slot];
  if (!take(s)) return;
  const bool was = s.state.load() != 0;
  s.drive = drive;
  for (int i = 0; i < kSteps; ++i) s.known[i] = false, s.count[i] = 0;
  s.close = 0;
  s.ids = 0;
  s.serial = s.taken = 0;
  s.state.store(state, std::memory_order_release);
  give(s);
  if (!was) g_bound.fetch_add(1);
}
void unbind(int slot) {
  if (slot < 0 || slot >= pose::kSlots) return;
  if (g_slots[slot].state.exchange(0) != 0) g_bound.fetch_sub(1);
}

bool latest(int slot, Now &out) {
  if (slot < 0 || slot >= pose::kSlots) return false;
  Slot &s = g_slots[slot];
  if (!s.state.load(std::memory_order_acquire) || !take(s)) return false;
  const bool fresh = s.ids && s.serial != s.taken;
  if (fresh) {
    out.ids.assign(s.id, s.id + s.ids);
    out.v.assign(s.v, s.v + width(out.ids));
    s.taken = s.serial;
  }
  give(s);
  return fresh;
}

void set(int slot, const Now &now) {
  if (slot < 0 || slot >= pose::kSlots || now.ids.empty() || now.ids.size() > kMax || now.v.size() != width(now.ids)) return;
  Slot &s = g_slots[slot];
  if (!s.state.load(std::memory_order_acquire) || !take(s)) return;
  if (s.drive) {
    const bool same = s.ids == now.ids.size() && std::equal(now.ids.begin(), now.ids.end(), s.id);
    memcpy(s.v, now.v.data(), now.v.size() * 2);
    if (!same) {
      std::copy(now.ids.begin(), now.ids.end(), s.id);
      s.ids = now.ids.size();
      for (int step = 0; step < kSteps; ++step)
        if (s.known[step]) mapTo(s, step);
    }
  }
  give(s);
}

std::string describe() {
  char b[320];
  snprintf(b, sizeof(b), "faces (cloth/pose/shape step): read %u/%u/%u, written %u/%u/%u, shaped without a frame %u, too busy %u%s%s%s%s", g_read[0].load(), g_read[1].load(),
           g_read[2].load(), g_written[0].load(), g_written[1].load(), g_written[2].load(), g_noFrame.load(), g_missed.load(), g_shapeStep ? "" : "; no shape step",
           g_fault[0] ? "; cloth STOPPED after bad memory" : "", g_fault[1] ? "; pose STOPPED after bad memory" : "", g_fault[2] ? "; shape STOPPED after bad memory" : "");
  return b;
}

} // namespace ve::face
