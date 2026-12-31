// ViceEditor - full-skeleton pose capture and playback (see posehook.h).
#include "posehook.h"
#include "gameabi.h"
#include "seh.h"
#include "facehook.h"
#include "game.h"
#include "posematch.h"
#include "vise.h"

#include <windows.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>

const vise_host_api_v1 *viseHost();
void hostLog(const char *fmt, ...);

namespace ve::pose {
namespace {

// ---- Game addresses (1.0.2.1), each checked against its first bytes ----
constexpr uint64_t kFkRva = 0x04DA5740u;
constexpr uint8_t kFkPrologue[16] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54,
                                     0x56, 0x57, 0x55, 0x53, 0x48, 0x81, 0xEC, 0x28};
constexpr uint64_t kPedSkeletonOfRva = 0x04E258A0u;
constexpr uint8_t kPedSkeletonPrologue[16] = {0x56, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x89, 0xCE,
                                              0xE8, 0x43, 0x00, 0x00, 0x00, 0x48, 0x85, 0xC0};
constexpr uint64_t kPedFromHandleRva = 0x0526E340u;
constexpr uint8_t kPedFromHandlePrologue[16] = {0x56, 0x48, 0x83, 0xEC, 0x20, 0xE8, 0x86, 0x8F,
                                                0x1C, 0xFB, 0x48, 0x85, 0xC0, 0x74, 0x1E, 0x48};

// Cloth moves in a job of its own that runs before the pose pass and reads the
// ped's animation frame, so clothes followed the ped's own idle while the body
// did what was recorded (VISE docs/re-deep/skeleton-pose section 6). Its
// argument: +0x28 frame, +0x30 the frame's layout, +0x38 the ped's animation
// component. The accessor gives the component's channel records, as for the pose pass.
constexpr uint64_t kClothRva = 0x048B0590u;
constexpr uint8_t kClothPrologue[16] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54,
                                        0x56, 0x57, 0x55, 0x53, 0xB8, 0x38, 0x84, 0x00};
constexpr uint64_t kRecordsOfRva = 0x05089470u;
constexpr uint8_t kRecordsOfPrologue[16] = {0x56, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0x81,
                                            0x98, 0x00, 0x00, 0x00, 0x48, 0x89, 0xCE, 0x48};

// Pose-state layout used to bound the records (VISE pose_fk_apply_thunk).
constexpr size_t kGroupCountOffset = 0x14, kGroupArrayOffset = 0x18, kGroupBoneCountOffset = 0x6C;
// A group's bones: 0x50 bytes each, rest rotation +0x00, rest position +0x10, rest scale +0x20.
constexpr size_t kGroupBonesOffset = 0x28, kBoneStride = 0x50;
constexpr size_t kBoneName = 0x30; // -> its name
constexpr uint32_t kMaxGroups = 64;
constexpr size_t kMaxFrameFloats = 65536;

#pragma pack(push, 1)
struct ChannelRecord {
  uint16_t translation, rotation, scale, unused0;
  uint32_t unused1;
};
#pragma pack(pop)
static_assert(sizeof(ChannelRecord) == 12, "12-byte record");

using FkFn = void (GAME_ABI *)(void *state, float *frame, const ChannelRecord *records);
using PedFromHandleFn = void *(GAME_ABI *)(const uint64_t *handle16);
using PedSkeletonOfFn = void *(GAME_ABI *)(void *ped);
using ClothFn = uint64_t (GAME_ABI *)(uint8_t *job);
using RecordsOfFn = uint8_t *const *(GAME_ABI *)(uint8_t *component);

FkFn g_original = nullptr;
PedFromHandleFn g_pedFromHandle = nullptr;
PedSkeletonOfFn g_skeletonOf = nullptr;
std::atomic<bool> g_installed{false}, g_disabled{false};
bool g_tried = false;
vise_handle_t g_hook{}, g_clothHook{};
ClothFn g_clothOriginal = nullptr;
RecordsOfFn g_recordsOf = nullptr;
std::atomic<bool> g_clothOff{false};
std::atomic<uint64_t> g_clothJobs{0}, g_clothFed{0}, g_clothOdd{0};

// One watched or driven state. Bones are copied in/out under a sequence lock:
// odd = being written.
enum Mode : int { Free = 0, Watch = 1, Drive = 2 };
struct Slot {
  std::atomic<uint64_t> state{0};
  std::atomic<int> mode{Free};
  std::atomic<uint32_t> seq{0};
  std::atomic<uint64_t> frameNo{0};
  std::atomic<uint64_t> seen{0}; // pass calls for this slot's state
  uint32_t count = 0;
  uint32_t scales = 0; // Watch: hash of the bones' scales
  PoseBone bones[kMaxPoseBones];
  PoseSize sizes[kMaxPoseBones];
  bool sized = false;            // Drive: sizes hold something
  uint32_t groupCount = 0;       // Watch: as captured. Drive: the skeleton mapTo is for
  PoseGroup groups[kMaxGroups];
  int32_t mapTo[kMaxGroups];     // Drive: first recorded bone of each of those groups, -1 = the game's
  // Drive: the skeleton as the pass last saw it, for the script thread to match.
  std::atomic<uint32_t> liveSeq{0};
  uint32_t liveCount = 0;
  PoseGroup live[kMaxGroups];
  posematch::Rest rest[kMaxPoseBones];
  // Script thread only: what the map was made from.
  uint32_t mappedSeq = 0;
  size_t mappedBones = 0;
  std::vector<PoseGroup> mappedGroups;
};
Slot g_slots[kSlots];
std::atomic<int> g_used{0};
std::atomic<uint64_t> g_calls{0}, g_matches{0}, g_noBones{0};
// Why a layout was refused: no groups, too many groups, a null group, too many bones.
std::atomic<uint64_t> g_why[4]{};
std::atomic<uint32_t> g_scaled{0}, g_scaleMoves{0}; // bones that aren't at full size; samples in which that changed
std::atomic<uint32_t> g_maxGroups{0}, g_maxBones{0}; // fast path: nothing watched or driven

bool startsWith(uintptr_t addr, const uint8_t *bytes, size_t n) {
  VE_TRY {
    return memcmp(reinterpret_cast<const void *>(addr), bytes, n) == 0;
  } VE_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

// Bones the state's groups declare (0 = not a layout we know).
void noteMax(std::atomic<uint32_t> &m, uint32_t v) {
  uint32_t cur = m.load(std::memory_order_relaxed);
  while (v > cur && !m.compare_exchange_weak(cur, v, std::memory_order_relaxed)) {}
}

size_t boneCount(const uint8_t *state) {
  uint32_t groups = *reinterpret_cast<const uint32_t *>(state + kGroupCountOffset);
  noteMax(g_maxGroups, groups);
  if (groups == 0) { g_why[0].fetch_add(1, std::memory_order_relaxed); return 0; }
  if (groups > kMaxGroups) { g_why[1].fetch_add(1, std::memory_order_relaxed); return 0; }
  const uintptr_t *ptrs = reinterpret_cast<const uintptr_t *>(state + kGroupArrayOffset);
  size_t total = 0;
  for (uint32_t g = 0; g < groups; ++g) {
    if (!ptrs[g]) { g_why[2].fetch_add(1, std::memory_order_relaxed); return 0; }
    uint16_t c = *reinterpret_cast<const uint16_t *>(ptrs[g] + kGroupBoneCountOffset);
    total += c;
  }
  noteMax(g_maxBones, uint32_t(total));
  if (total > kMaxPoseBones) { g_why[3].fetch_add(1, std::memory_order_relaxed); return 0; }
  return total;
}

// The state's groups, each with a hash of its rest pose: the same garment has the
// same key on another ped, in another place, or in another session.
uint32_t readGroups(const uint8_t *state, PoseGroup *out) {
  uint32_t groups = *reinterpret_cast<const uint32_t *>(state + kGroupCountOffset);
  const uintptr_t *ptrs = reinterpret_cast<const uintptr_t *>(state + kGroupArrayOffset);
  for (uint32_t g = 0; g < groups; ++g) {
    uint32_t n = *reinterpret_cast<const uint16_t *>(ptrs[g] + kGroupBoneCountOffset), h = 2166136261u;
    const uint8_t *bones = *reinterpret_cast<const uint8_t *const *>(ptrs[g] + kGroupBonesOffset);
    for (uint32_t i = 0; bones && i < n; ++i) {
      const uint32_t *w = reinterpret_cast<const uint32_t *>(bones + i * kBoneStride);
      for (int k : {0, 1, 2, 4, 5, 6}) h = (h ^ w[k]) * 16777619u;
    }
    out[g].key = h;
    out[g].bones = n;
  }
  return groups;
}

inline bool shared(uint16_t c) { return (c & 0x8000u) != 0; }
inline uint32_t idx(uint16_t c) { return c & 0x7FFFu; }

// A channel whose four words are all ones means "this bone at rest". It is kept
// as a zero quaternion / a NaN position, and written back as all ones.
inline bool atRest(const float *v) { return *reinterpret_cast<const uint32_t *>(v) == 0xFFFFFFFFu; }

void copyOut(Slot &s, const float *frame, const ChannelRecord *rec, size_t bones, const uint8_t *state) {
  s.seq.fetch_add(1, std::memory_order_acq_rel); // odd
  s.groupCount = readGroups(state, s.groups);
  uint32_t scaled = 0, scales = 2166136261u;
  for (size_t i = 0; i < bones; ++i) {
    PoseBone &b = s.bones[i];
    const ChannelRecord &r = rec[i];
    // Shared channels are read too: the pass uses their value like any other.
    const float *q = idx(r.rotation) + 4 <= kMaxFrameFloats ? frame + idx(r.rotation) : nullptr;
    if (q && !atRest(q)) {
      for (int k = 0; k < 4; ++k) b.q[k] = packUnit(q[k]);
    } else {
      b.q[0] = b.q[1] = b.q[2] = b.q[3] = 0;
    }
    const float *t = idx(r.translation) + 3 <= kMaxFrameFloats ? frame + idx(r.translation) : nullptr;
    if (t && !atRest(t)) {
      b.t[0] = t[0];
      b.t[1] = t[1];
      b.t[2] = t[2];
    } else {
      b.t[0] = NAN;
      b.t[1] = b.t[2] = 0;
    }
    const float *z = idx(r.scale) + 3 <= kMaxFrameFloats ? frame + idx(r.scale) : nullptr;
    PoseSize &size = s.sizes[i];
    const bool sizeRest = !z || atRest(z) || !std::isfinite(z[0] + z[1] + z[2]);
    for (int k = 0; k < 3; ++k) size.s[k] = sizeRest ? kSizeAtRest : packSize(z[k]);
    if (!sizeRest && (fabsf(z[0] - 1.f) > 0.01f || fabsf(z[1] - 1.f) > 0.01f || fabsf(z[2] - 1.f) > 0.01f)) {
      ++scaled;
      for (int k = 0; k < 3; ++k) scales = (scales ^ uint32_t(int(z[k] * 100.f))) * 16777619u;
    }
  }
  noteMax(g_scaled, scaled);
  if (s.scales && s.scales != scales) g_scaleMoves.fetch_add(1, std::memory_order_relaxed);
  s.scales = scales;
  s.count = uint32_t(bones);
  s.frameNo.fetch_add(1, std::memory_order_relaxed);
  s.seq.fetch_add(1, std::memory_order_acq_rel); // even
}

// The skeleton differs from the one the map was made for: hand it to the script thread.
void publishLive(Slot &s, const uint8_t *state, const PoseGroup *now, uint32_t groups) {
  bool same = groups == s.liveCount;
  for (uint32_t g = 0; g < groups && same; ++g) same = s.live[g] == now[g];
  if (same) return;
  s.liveSeq.fetch_add(1, std::memory_order_acq_rel); // odd
  const uintptr_t *ptrs = reinterpret_cast<const uintptr_t *>(state + kGroupArrayOffset);
  size_t at = 0;
  for (uint32_t g = 0; g < groups; ++g) {
    s.live[g] = now[g];
    const uint8_t *b = *reinterpret_cast<const uint8_t *const *>(ptrs[g] + kGroupBonesOffset);
    for (uint32_t i = 0; i < now[g].bones; ++i, ++at)
      if (b) memcpy(s.rest[at].t, b + i * kBoneStride + 0x10, 12);
  }
  s.liveCount = groups;
  s.liveSeq.fetch_add(1, std::memory_order_acq_rel); // even
}

void copyGroupIn(const PoseBone *from, const PoseSize *sizes, size_t n, float *frame, const ChannelRecord *rec, size_t floats) {
  const uint32_t rest[4] = {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu};
  for (size_t i = 0; i < n; ++i) {
    const PoseBone &b = from[i];
    const ChannelRecord &r = rec[i];
    if (!shared(r.rotation) && idx(r.rotation) + 4 <= floats && b.q[0] != kLiveQ) {
      float *dst = frame + idx(r.rotation);
      float q[4] = {unpackUnit(b.q[0]), unpackUnit(b.q[1]), unpackUnit(b.q[2]), unpackUnit(b.q[3])};
      float len = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
      if (len > 0.5f)
        for (int k = 0; k < 4; ++k) dst[k] = q[k] / len;
      else
        memcpy(dst, rest, 16); // it was at rest; left alone, it kept the live game's own pose
    }
    if (!shared(r.translation) && idx(r.translation) + 4 <= floats && !std::isinf(b.t[0])) {
      float *dst = frame + idx(r.translation);
      if (std::isnan(b.t[0])) memcpy(dst, rest, 16);
      else memcpy(dst, b.t, 12);
    }
    if (sizes && !shared(r.scale) && idx(r.scale) + 4 <= floats && sizes[i].s[0] != kLiveSize) {
      float *dst = frame + idx(r.scale);
      if (sizes[i].s[0] == kSizeAtRest) {
        memcpy(dst, rest, 16);
      } else {
        if (atRest(dst)) dst[3] = 1.f; // the fourth is kept as the game wrote it, unless that was the marker
        for (int k = 0; k < 3; ++k) dst[k] = unpackSize(sizes[i].s[k]);
      }
    }
  }
}

// forCloth: several of a ped's cloth jobs can run at once, so only the pose pass
// (one per ped) reports the live skeleton.
void copyIn(Slot &s, float *frame, const ChannelRecord *rec, const uint8_t *state, size_t floats, bool forCloth) {
  uint32_t before = s.seq.load(std::memory_order_acquire);
  if (before & 1) return; // being written: keep this frame's own pose
  PoseGroup now[kMaxGroups];
  const uint32_t groups = readGroups(state, now);
  if (!forCloth) publishLive(s, state, now, groups);
  bool used[kMaxGroups] = {};
  size_t at = 0;
  for (uint32_t g = 0; g < groups; at += now[g].bones, ++g) {
    // The map's entry for this group: normally the same place; while the script
    // thread catches up with a change, wherever the map has it.
    int from = -1;
    if (g < s.groupCount && s.groups[g] == now[g] && !used[g]) from = int(g);
    for (uint32_t m = 0; from < 0 && m < s.groupCount && m < kMaxGroups; ++m)
      if (!used[m] && s.groups[m] == now[g]) from = int(m);
    if (from < 0) continue;
    used[from] = true;
    const int32_t start = s.mapTo[from];
    if (start < 0 || size_t(start) + now[g].bones > s.count) continue; // not in the recording: the game's own
    copyGroupIn(s.bones + start, s.sized ? s.sizes + start : nullptr, now[g].bones, frame, rec + at, floats);
  }
  if (s.seq.load(std::memory_order_acquire) != before) return; // torn: the next frame fixes it
}

// SEH-only body (no C++ objects with destructors in here).
void apply(void *state, float *frame, const ChannelRecord *records) {
  VE_TRY {
    const auto key = reinterpret_cast<uint64_t>(state);
    for (Slot &s : g_slots) {
      int mode = s.mode.load(std::memory_order_acquire);
      if (mode == Free || s.state.load(std::memory_order_acquire) != key) continue;
      g_matches.fetch_add(1, std::memory_order_relaxed);
      s.seen.fetch_add(1, std::memory_order_relaxed);
      size_t bones = boneCount(static_cast<const uint8_t *>(state));
      if (!bones) {
        g_noBones.fetch_add(1, std::memory_order_relaxed);
        return;
      }
      if (mode == Watch) copyOut(s, frame, records, bones, static_cast<const uint8_t *>(state));
      else copyIn(s, frame, records, static_cast<const uint8_t *>(state), kMaxFrameFloats, false);
      return;
    }
  } VE_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
    g_disabled.store(true);
  }
}

GAME_ABI void detour(void *state, float *frame, const ChannelRecord *records) {
  if (g_used.load(std::memory_order_acquire) > 0 && !g_disabled.load(std::memory_order_relaxed) && state &&
      frame && records)
  {
    g_calls.fetch_add(1, std::memory_order_relaxed);
    apply(state, frame, records);
  }
  g_original(state, frame, records);
}

template <class T> T at(const uint8_t *p, size_t off) { return *reinterpret_cast<const T *>(p + off); }

// SEH-only body, like apply().
void feedCloth(uint8_t *job) {
  VE_TRY {
    float *frame = at<float *>(job, 0x28);
    const uint8_t *layout = at<const uint8_t *>(job, 0x30);
    uint8_t *component = at<uint8_t *>(job, 0x38);
    if (!frame || !layout || !component) return;
    const uint8_t *a = at<const uint8_t *>(component, 0x98);
    const uint8_t *b = a ? at<const uint8_t *>(a, 0x80) : nullptr;
    const uint8_t *state = b ? at<const uint8_t *>(b, 0x40) : nullptr;
    if (!state) return;
    for (Slot &s : g_slots) {
      if (s.mode.load(std::memory_order_acquire) != Drive ||
          s.state.load(std::memory_order_acquire) != reinterpret_cast<uint64_t>(state)) continue;
      g_clothJobs.fetch_add(1, std::memory_order_relaxed);
      // The component's records only fit a frame laid out as the component's own (+8).
      const uint32_t bytes = at<uint32_t>(layout, 0x34);
      if (at<uint64_t>(layout, 0x28) != at<uint64_t>(component, 8 + 0x28) || bytes != at<uint32_t>(component, 8 + 0x34) ||
          !boneCount(state)) {
        g_clothOdd.fetch_add(1, std::memory_order_relaxed);
        return;
      }
      uint8_t *const *held = g_recordsOf(component);
      if (!held || !*held) return;
      const size_t floats = bytes / 4 < kMaxFrameFloats ? bytes / 4 : kMaxFrameFloats;
      copyIn(s, frame, reinterpret_cast<const ChannelRecord *>(*held + 0x20), state, floats, true);
      g_clothFed.fetch_add(1, std::memory_order_relaxed);
      return;
    }
  } VE_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
    g_clothOff.store(true);
  }
}

std::atomic<void (*)(uint8_t *)> g_tap{nullptr};

GAME_ABI uint64_t clothDetour(uint8_t *job) {
  if (auto tap = g_tap.load(std::memory_order_acquire); tap && job) tap(job);
  if (job) face::onCloth(job);
  if (job && g_used.load(std::memory_order_acquire) > 0 && !g_disabled.load(std::memory_order_relaxed) &&
      !g_clothOff.load(std::memory_order_relaxed))
    feedCloth(job);
  return g_clothOriginal(job);
}

int groupsOf(uint64_t state) {
  VE_TRY {
    return int(*reinterpret_cast<const uint32_t *>(state + kGroupCountOffset));
  } VE_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
    return 0;
  }
}

uint64_t resolve(const uint64_t handle[2]) {
  VE_TRY {
    void *ped = g_pedFromHandle(handle);
    if (!ped) return 0;
    void *state = g_skeletonOf(ped);
    return reinterpret_cast<uint64_t>(state);
  } VE_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
    return 0;
  }
}

int take(uint64_t state, int mode) {
  if (!state) return -1;
  for (int i = 0; i < kSlots; ++i) {
    Slot &s = g_slots[i];
    int expected = Free;
    if (s.mode.load() == Free && s.mode.compare_exchange_strong(expected, -1)) { // reserve
      s.count = 0;
      s.sized = false;
      s.groupCount = 0;
      s.liveCount = 0;
      s.mappedSeq = 0;
      s.mappedBones = 0;
      s.mappedGroups.clear();
      s.frameNo = 0;
      s.seen = 0;
      s.state.store(state, std::memory_order_release);
      s.mode.store(mode, std::memory_order_release);
      g_used.fetch_add(1);
      face::bind(i, state, mode == Drive);
      return i;
    }
  }
  return -1;
}

void release(int slot) {
  if (slot < 0 || slot >= kSlots) return;
  Slot &s = g_slots[slot];
  if (s.mode.load() <= Free) return;
  face::unbind(slot);
  s.mode.store(Free, std::memory_order_release);
  s.state.store(0, std::memory_order_release);
  g_used.fetch_sub(1);
}

} // namespace

bool install() {
  if (g_installed) return true;
  if (g_tried) return false;
  g_tried = true;
  const vise_host_api_v1 *host = viseHost();
  uintptr_t base = reinterpret_cast<uintptr_t>(getGameBase());
  if (!canHook(host) || !base) {
    hostLog("pose: no hook support (VISE 1.6+ and the 1.0.2.1 game image are needed); poses off");
    return false;
  }
  if (!startsWith(base + kPedSkeletonOfRva, kPedSkeletonPrologue, 16) ||
      !startsWith(base + kPedFromHandleRva, kPedFromHandlePrologue, 16)) {
    hostLog("pose: this game build differs from 1.0.2.1 (ped skeleton lookups not found); poses off");
    return false;
  }
  g_skeletonOf = reinterpret_cast<PedSkeletonOfFn>(base + kPedSkeletonOfRva);
  g_pedFromHandle = reinterpret_cast<PedFromHandleFn>(base + kPedFromHandleRva);

  vise_hook_desc_v1 d{};
  d.size = sizeof(d);
  d.target_rva = kFkRva;
  d.detour = reinterpret_cast<void *>(&detour);
  d.original = reinterpret_cast<void **>(&g_original);
  d.expected = kFkPrologue;
  d.expected_len = sizeof(kFkPrologue);
  vise_status_t st = placeHook(host, &d, &g_hook);
  if (st != VISE_OK) {
    // ALREADY_REGISTERED: another plugin (or VISE's own vise.anim_pose service,
    // once a Luau script uses it) owns the pass. Ghosts still move, unposed.
    hostLog("pose: hook at 0x%08llX refused (%s); poses off", (unsigned long long)kFkRva, vise_status_name(st));
    return false;
  }
  g_installed = true;
  hostLog("pose: skeletal pass hooked");

  // Cloth is extra: without it poses still play, with clothes that lag behind them.
  if (!startsWith(base + kRecordsOfRva, kRecordsOfPrologue, 16)) {
    hostLog("pose: cloth not hooked (records lookup not found)");
    return true;
  }
  g_recordsOf = reinterpret_cast<RecordsOfFn>(base + kRecordsOfRva);
  vise_hook_desc_v1 c{};
  c.size = sizeof(c);
  c.target_rva = kClothRva;
  c.detour = reinterpret_cast<void *>(&clothDetour);
  c.original = reinterpret_cast<void **>(&g_clothOriginal);
  c.expected = kClothPrologue;
  c.expected_len = sizeof(kClothPrologue);
  st = placeHook(host, &c, &g_clothHook);
  hostLog("pose: cloth job %s%s", st == VISE_OK ? "hooked" : "hook refused: ", st == VISE_OK ? "" : vise_status_name(st));
  return true;
}

bool active() { return g_installed && !g_disabled; }
void tapCloth(void (*tap)(uint8_t *job)) { g_tap.store(tap, std::memory_order_release); }

uint64_t stateOf(const Entity &ped) {
  if (!g_installed || !ped.valid()) return 0;
  const uint64_t handle[2] = {ped.a, ped.b};
  return resolve(handle);
}

namespace {
// SEH only.
bool readArms(const uint8_t *state, uint32_t *key, arms::Skeleton *out) {
  VE_TRY {
    const uint32_t groups = *reinterpret_cast<const uint32_t *>(state + kGroupCountOffset);
    if (!groups || groups > kMaxGroups) return false;
    static PoseGroup s_groups[kMaxGroups]; // script thread only
    readGroups(state, s_groups);
    const uintptr_t *ptrs = reinterpret_cast<const uintptr_t *>(state + kGroupArrayOffset);
    for (uint32_t g = 0; g < groups; ++g) {
      const uint32_t n = s_groups[g].bones;
      const uint8_t *bones = *reinterpret_cast<const uint8_t *const *>(ptrs[g] + kGroupBonesOffset);
      if (!bones || n < 8 || n > kMaxPoseBones) continue;
      int found = 0;
      for (uint32_t i = 0; i < n && found < 8; ++i) {
        const uint8_t *b = bones + size_t(i) * kBoneStride;
        const char *name = *reinterpret_cast<const char *const *>(b + kBoneName);
        if (!name || name[0] != 'S') continue;
        for (int side = 0; side < 2; ++side)
          for (int k = 0; k < 4; ++k) {
            if (out->arm[side].bone[k] >= 0 || strcmp(name, arms::kNames[side][k]) != 0) continue;
            const float *v = reinterpret_cast<const float *>(b);
            out->arm[side].bone[k] = int(i);
            out->arm[side].rest[k] = {{v[0], v[1], v[2], v[3]}, {v[4], v[5], v[6]}};
            ++found;
          }
      }
      if (found == 8) {
        *key = s_groups[g].key;
        return true;
      }
      for (arms::Arm &a : out->arm)
        for (int &b : a.bone) b = -1;
    }
    return false;
  } VE_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}
} // namespace

arms::Skeleton armsOf(uint64_t state, uint32_t *key) {
  arms::Skeleton s;
  *key = 0;
  s.known = state && readArms(reinterpret_cast<const uint8_t *>(state), key, &s);
  return s;
}

int watch(uint64_t state) { return active() ? take(state, Watch) : -1; }
void unwatch(int slot) { release(slot); }

bool latest(int slot, PoseFrame &out, uint64_t *frameNo) {
  if (slot < 0 || slot >= kSlots) return false;
  Slot &s = g_slots[slot];
  for (int attempt = 0; attempt < 4; ++attempt) {
    uint32_t before = s.seq.load(std::memory_order_acquire);
    if (before & 1) { YieldProcessor(); continue; }
    uint32_t n = s.count;
    if (n == 0 || n > kMaxPoseBones) return false;
    out.bones.assign(s.bones, s.bones + n);
    out.sizes.assign(s.sizes, s.sizes + n);
    out.groups.assign(s.groups, s.groups + (s.groupCount < kMaxGroups ? s.groupCount : kMaxGroups));
    if (frameNo) *frameNo = s.frameNo.load();
    if (s.seq.load(std::memory_order_acquire) == before) return true;
  }
  return false;
}

int drive(uint64_t state) { return active() ? take(state, Drive) : -1; }

// Script thread: where each group of the live skeleton is in this pose. False
// when nothing changed since the last time.
bool matchLive(Slot &s, const PoseFrame &pose, std::vector<PoseGroup> &live, std::vector<int> &to) {
  const uint32_t seq = s.liveSeq.load(std::memory_order_acquire);
  if (seq == 0 || (seq & 1)) return false; // not seen yet, or being written
  if (seq == s.mappedSeq && pose.bones.size() == s.mappedBones && pose.groups == s.mappedGroups) return false;
  live.assign(s.live, s.live + (s.liveCount < kMaxGroups ? s.liveCount : kMaxGroups));
  size_t total = 0;
  for (const PoseGroup &g : live) total += g.bones;
  if (total > kMaxPoseBones) return false;
  std::vector<posematch::Rest> rest(s.rest, s.rest + total);
  if (s.liveSeq.load(std::memory_order_acquire) != seq) return false;
  to = pose.groups.empty() ? posematch::byRest(live, rest, pose.bones) : posematch::byKey(live, pose.groups);
  s.mappedSeq = seq;
  s.mappedBones = pose.bones.size();
  s.mappedGroups = pose.groups;
  static int s_logged = 0;
  if (s_logged < 40) {
    ++s_logged;
    size_t missing = 0, lost = 0, moved = 0, at = 0;
    for (size_t g = 0; g < live.size(); at += live[g].bones, ++g) {
      if (to[g] < 0) { ++missing; lost += live[g].bones; }
      else moved += size_t(to[g]) != at;
    }
    hostLog("pose: slot %d matched by %s: %zu groups / %zu bones here, %zu bones recorded; %zu groups were in another place, "
            "%zu (%zu bones) not recorded",
            int(&s - g_slots), pose.groups.empty() ? "rest pose" : "key", live.size(), total, pose.bones.size(), moved, missing, lost);
  }
  return true;
}

void setPose(int slot, const PoseFrame &pose) {
  if (slot < 0 || slot >= kSlots || pose.bones.empty()) return;
  Slot &s = g_slots[slot];
  std::vector<PoseGroup> live;
  std::vector<int> to;
  const bool remap = matchLive(s, pose, live, to);
  uint32_t n = uint32_t(pose.bones.size() < kMaxPoseBones ? pose.bones.size() : kMaxPoseBones);
  s.seq.fetch_add(1, std::memory_order_acq_rel);
  memcpy(s.bones, pose.bones.data(), n * sizeof(PoseBone));
  s.sized = pose.sizes.size() == pose.bones.size();
  if (s.sized) memcpy(s.sizes, pose.sizes.data(), n * sizeof(PoseSize));
  s.count = n;
  if (remap) {
    s.groupCount = uint32_t(live.size());
    for (size_t g = 0; g < live.size(); ++g) {
      s.groups[g] = live[g];
      s.mapTo[g] = to[g];
    }
  }
  s.seq.fetch_add(1, std::memory_order_acq_rel);
}

void undrive(int slot) { release(slot); }

void clearAll() {
  for (int i = 0; i < kSlots; ++i) release(i);
}

int meshGroups(const Entity &ped) {
  const uint64_t state = stateOf(ped);
  return state ? groupsOf(state) : 0;
}

uint64_t seen(int slot) { return slot >= 0 && slot < kSlots ? g_slots[slot].seen.load() : 0; }

std::string describe() {
  char buf[640];
  snprintf(buf, sizeof(buf),
           "pose pass: %u bones not at full size, changing in %u samples; %s, %llu calls while watching, %llu matched a watched ped, %llu refused (no groups %llu, "
           "over %u groups %llu, null group %llu, over %u bones %llu; most groups %u, most bones %u), %d slots in use; "
           "cloth jobs of driven peds %llu, fed %llu, other layout %llu%s",
           g_scaled.load(), g_scaleMoves.load(), !g_installed ? "not hooked" : (g_disabled ? "DISABLED after a fault" : "hooked"),
           (unsigned long long)g_calls.load(), (unsigned long long)g_matches.load(),
           (unsigned long long)g_noBones.load(), (unsigned long long)g_why[0].load(), kMaxGroups,
           (unsigned long long)g_why[1].load(), (unsigned long long)g_why[2].load(), kMaxPoseBones,
           (unsigned long long)g_why[3].load(), g_maxGroups.load(), g_maxBones.load(), g_used.load(),
           (unsigned long long)g_clothJobs.load(), (unsigned long long)g_clothFed.load(), (unsigned long long)g_clothOdd.load(),
           g_clothOff.load() ? " (stopped after a fault)" : "");
  return buf;
}

} // namespace ve::pose
