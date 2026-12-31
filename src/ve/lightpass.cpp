// ViceEditor - Photo Studio's lights without photo mode (see lightpass.h).
#include "lightpass.h"
#include "gameabi.h"
#include "seh.h"
#include "game.h"
#include "nat.h"
#include "vise.h"

#include <intrin.h>
#include <windows.h>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

const vise_host_api_v1 *viseHost();

namespace ve::lightpass {
namespace {

// 1.0.2.1, both checked against their first bytes. Begin runs on the first frame
// after a request, with the light manager (its first field: 0 off, 1 asked for,
// 2 photo mode). Presets fetches what the light presets use.
constexpr uint64_t kManagerPtrRva = 0x0A02D000u;
constexpr uint64_t kBeginRva = 0x02361930u, kPresetsRva = 0x02361A20u;
constexpr uint8_t kBeginBytes[16] = {0x56, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x89, 0xCE,
                                     0xC7, 0x01, 0x02, 0x00, 0x00, 0x00, 0xE8, 0x2D};
constexpr uint8_t kPresetsBytes[16] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54,
                                       0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x48};
// The lamp in the world: the scene's drawing asks "is the light manager in photo mode?" once
// a frame, and draws the picked light's lamp if so. The question is a function of its own,
// asked from all over the game; only that one asker, known by where it goes back to, hears yes.
constexpr uint64_t kIsPhotoRva = 0x04EEC1E0u, kLampCallRva = 0x017BE125u;
constexpr uint8_t kIsPhotoBytes[16] = {0x83, 0xF9, 0x02, 0x0F, 0x94, 0xC0, 0xC3, 0xCC,
                                       0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC};
constexpr uint8_t kLampCallBytes[16] = {0xE8, 0xB6, 0xE0, 0x72, 0x03, 0x88, 0x44, 0x24,
                                        0x6B, 0xE8, 0x3D, 0x56, 0xE7, 0xFE, 0x84, 0xC0};
// And one more asker: "is this person lit by the lights?" says no outside photo mode.
constexpr uint64_t kLitBackRva = 0x02362133u;
using IsPhotoFn = bool (GAME_ABI *)(int state);
IsPhotoFn g_isPhoto = nullptr;
vise_handle_t g_lampHook{};
uintptr_t g_lampBack = 0, g_litBack = 0;
std::atomic<bool> g_lamp{false};
std::atomic<unsigned> g_lampDrawn{0};
bool g_lampReady = false;
// The object the lights hang on: made by attach from the manager's list, deleted by its handle.
constexpr uint64_t kAttachRva = 0x02361D60u, kDeleteRva = 0x035C4BA0u;
constexpr uint8_t kAttachBytes[16] = {0x55, 0x41, 0x57, 0x41, 0x56, 0x56, 0x57, 0x53,
                                      0x48, 0x83, 0xEC, 0x48, 0x48, 0x8D, 0x6C, 0x24};
constexpr uint8_t kDeleteBytes[16] = {0x81, 0xF9, 0xFF, 0xFF, 0x01, 0x00, 0x74, 0x46,
                                      0x48, 0x8B, 0x15, 0x39, 0x97, 0x5F, 0x07, 0x89};
constexpr uint64_t kObjectPoolRva = 0x0ABBE2E8u; // read by the delete above
// Every light in the scene, and what each came to this frame (for the log only).
constexpr uint64_t kSceneCountRva = 0x0957F18Cu, kSceneListRva = 0x0957F190u, kSceneResultRva = 0x0957F1A0u;
// How the object comes to light anything: once near the focus its render record is marked near,
// then a light is built for each description (rebuild does that) and put in the world.
constexpr uint64_t kRecordRva = 0x05162130u, kRebuildRva = 0x035C9E90u, kFocusRva = 0x04F8C5C0u;
constexpr uint8_t kRecordBytes[16] = {0xB8, 0x11, 0x05, 0x00, 0x00, 0x48, 0x8D, 0x15, 0x74, 0xD2, 0xA5, 0x05, 0xC4, 0xE2, 0x78, 0xF7};
constexpr uint8_t kRebuildBytes[16] = {0x56, 0x48, 0x83, 0xEC, 0x20, 0x31, 0xD2, 0x48, 0x89, 0xCE, 0xE8, 0x01, 0x7B, 0x94, 0xFD, 0x8B};
constexpr uint8_t kFocusBytes[16] = {0x56, 0x48, 0x83, 0xEC, 0x30, 0x48, 0x89, 0xCE, 0xE8, 0x53, 0x00, 0x00, 0x00, 0x48, 0x85, 0xC0};
constexpr uint64_t kNearListRva = 0x0895E2A8u; // owners of lights: x, y, z, radius squared, id
using RecordFn = uint8_t *(GAME_ABI *)(unsigned component);
using RebuildFn = void (GAME_ABI *)(uint8_t *entity);
using FocusFn = void (GAME_ABI *)(float *out);
constexpr unsigned kNoHolder = 0x1FFFFu;
constexpr float kHolderFar = 100.f;
using DeleteFn = void (GAME_ABI *)(unsigned handle);
using ManagerFn = void (GAME_ABI *)(int32_t *manager);
ManagerFn g_begin = nullptr, g_presets = nullptr;
vise_handle_t g_hook{};
std::atomic<bool> g_asked{false}, g_live{false};
bool g_installed = false, g_told = false;

bool same(uintptr_t at, const uint8_t *bytes) {
  VE_TRY {
    return memcmp(reinterpret_cast<const void *>(at), bytes, 16) == 0;
  } VE_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

struct Look { int state; unsigned lights, entity, peds; };
bool look(uintptr_t base, Look &o) { // SEH only: no destructors
  VE_TRY {
    const uint8_t *m = *reinterpret_cast<const uint8_t *const *>(base + kManagerPtrRva);
    if (!m) return false;
    o = {*reinterpret_cast<const int *>(m), *reinterpret_cast<const unsigned *>(m + 0x24),
         *reinterpret_cast<const unsigned *>(m + 0x48), *reinterpret_cast<const unsigned *>(m + 0x3C)};
    return true;
  } VE_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

uint8_t *holderAt(uintptr_t base, unsigned handle) { // null: gone. Call under __try
  const uint8_t *pool = *reinterpret_cast<const uint8_t *const *>(base + kObjectPoolRva);
  const unsigned slot = handle & kNoHolder;
  if (!pool || slot == kNoHolder) return nullptr;
  const unsigned entry = (*reinterpret_cast<const unsigned *const *>(pool + 0x28))[slot];
  const unsigned used = *reinterpret_cast<const unsigned *>(pool + 0x30);
  if ((entry & used) != used || (entry & 0x7FE0000u) != (handle & 0xFFFE0000u)) return nullptr;
  uint8_t *first = *reinterpret_cast<uint8_t *const *>(pool);
  return first ? first + uint64_t(slot) * *reinterpret_cast<const unsigned *>(pool + 8) : nullptr;
}

struct Holder { bool there; float x, y, z; int alpha; };
Holder holder(uintptr_t base) { // SEH only
  Holder h{};
  VE_TRY {
    const uint8_t *m = *reinterpret_cast<const uint8_t *const *>(base + kManagerPtrRva);
    const uint8_t *o = m ? holderAt(base, *reinterpret_cast<const unsigned *>(m + 0x48)) : nullptr;
    if (!o) return h;
    // Meters within a 32 m cell, and the cell's two numbers in the last four bytes.
    const float *p = reinterpret_cast<const float *>(o + 0x70);
    const int16_t *cell = reinterpret_cast<const int16_t *>(o + 0x7C);
    h = {true, p[0] + cell[0] * 32.f, p[1] + cell[1] * 32.f, p[2], o[0x90]};
  } VE_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
    h.there = false;
  }
  return h;
}

bool attachAgain(uintptr_t base) { // SEH only
  VE_TRY {
    uint8_t *m = *reinterpret_cast<uint8_t *const *>(base + kManagerPtrRva);
    const unsigned n = m ? *reinterpret_cast<const unsigned *>(m + 0x24) : 0;
    uint8_t *lights = m ? *reinterpret_cast<uint8_t *const *>(m + 0x28) : nullptr;
    if (!n || n > 16 || !lights) return false;
    for (unsigned i = 0; i < n; ++i)
      if (!*reinterpret_cast<const uint64_t *>(lights + i * 0x90 + 0x88)) return false; // not described yet
    unsigned &handle = *reinterpret_cast<unsigned *>(m + 0x48);
    if (holderAt(base, handle)) reinterpret_cast<DeleteFn>(base + kDeleteRva)(handle);
    handle = kNoHolder;
    reinterpret_cast<ManagerFn>(base + kAttachRva)(reinterpret_cast<int32_t *>(m));
    // Each is told from the object's place: have the next update work them out again.
    for (unsigned i = 0; i < n; ++i) lights[i * 0x90 + 0x80] = lights[i * 0x90 + 0x81] = 1;
    return true;
  } VE_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

struct Lit { int listed; float asked, came, reach; unsigned alpha, state, flags, result; };
int litNow(uintptr_t base, Lit *out, int max) { // SEH only. Our lights in the scene's list; -1: can't be read
  VE_TRY {
    const uint8_t *m = *reinterpret_cast<const uint8_t *const *>(base + kManagerPtrRva);
    const uint8_t *own = m ? holderAt(base, *reinterpret_cast<const unsigned *>(m + 0x48)) : nullptr;
    const unsigned count = *reinterpret_cast<const unsigned *>(base + kSceneCountRva);
    const uint8_t *list = *reinterpret_cast<const uint8_t *const *>(base + kSceneListRva);
    const uint8_t *res = *reinterpret_cast<const uint8_t *const *>(base + kSceneResultRva);
    if (!own || !list || !res || count > 100000) return -1;
    int n = 0;
    for (unsigned i = 0; i < count && n < max; ++i) {
      const uint8_t *l = *reinterpret_cast<const uint8_t *const *>(list + i * 24ull);
      if (!l || *reinterpret_cast<const uint8_t *const *>(l + 0xE8) != own) continue;
      const uint8_t *d = *reinterpret_cast<const uint8_t *const *>(l + 0xE0), *r = res + i * 12ull;
      if (!d) continue;
      out[n++] = {int(count), *reinterpret_cast<const float *>(d + 0x2C), *reinterpret_cast<const float *>(r),
                  *reinterpret_cast<const float *>(d + 0x0C), l[0x90], l[0xF0],
                  *reinterpret_cast<const unsigned *>(l + 0xF8), r[8]};
    }
    return n;
  } VE_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
    return -1;
  }
}

// Each step between the object and the light it gives, as the game has them now.
struct Chain {
  bool record, marked, listed, model;
  unsigned built, placed;      // lights built for it, and those of them in the world
  unsigned alpha, flags;       // of the first
  float radius, focusAway;     // the distance it is kept within, and how far the focus is
  unsigned scene;              // lights of any kind in the scene's list
};
bool chain(uintptr_t base, Chain &o) { // SEH only
  VE_TRY {
    o = {};
    o.radius = o.focusAway = -1.f;
    const uint8_t *m = *reinterpret_cast<const uint8_t *const *>(base + kManagerPtrRva);
    const unsigned handle = m ? *reinterpret_cast<const unsigned *>(m + 0x48) : kNoHolder;
    const uint8_t *own = holderAt(base, handle);
    if (!own) return false;
    o.scene = *reinterpret_cast<const unsigned *>(base + kSceneCountRva);
    const uint8_t *def = *reinterpret_cast<const uint8_t *const *>(own + 0x20);
    o.model = def && (def[0x84] & 8);
    const uint8_t *rec = reinterpret_cast<RecordFn>(base + kRecordRva)(*reinterpret_cast<const unsigned *>(own + 0x9C));
    o.record = rec != nullptr;
    if (rec) {
      o.marked = (rec[0x59] & 2) != 0;
      o.built = *reinterpret_cast<const unsigned *>(rec + 0x2C);
      const uint8_t *const *lights = *reinterpret_cast<const uint8_t *const *const *>(rec + 0x30);
      for (unsigned i = 0; lights && i < o.built && i < 16; ++i) {
        if ((*reinterpret_cast<const unsigned *>(lights[i] + 0xA4) & 0xFFFE) != 0x7FFE) ++o.placed;
        if (!i) o.alpha = lights[i][0x90], o.flags = *reinterpret_cast<const unsigned *>(lights[i] + 0xF8);
      }
    }
    alignas(16) float at[4] = {};
    reinterpret_cast<FocusFn>(base + kFocusRva)(at);
    const int16_t *cell = reinterpret_cast<const int16_t *>(own + 0x7C);
    const float *p = reinterpret_cast<const float *>(own + 0x70);
    const float dx = p[0] + cell[0] * 32.f - at[0], dy = p[1] + cell[1] * 32.f - at[1], dz = p[2] - at[2];
    o.focusAway = sqrtf(dx * dx + dy * dy + dz * dz);
    const uint8_t *pool = *reinterpret_cast<const uint8_t *const *>(base + kObjectPoolRva);
    const unsigned slot = handle & kNoHolder, entry = (*reinterpret_cast<const unsigned *const *>(pool + 0x28))[slot];
    const unsigned id = ((entry << 5) & 0xFFC00000u) | (4u << 17) | slot; // 4: an object
    const uint8_t *near_ = reinterpret_cast<const uint8_t *>(base + kNearListRva);
    const unsigned n = *reinterpret_cast<const unsigned *>(near_ + 0x44);
    const unsigned *ids = *reinterpret_cast<const unsigned *const *>(near_ + 0x48);
    const float *r2 = *reinterpret_cast<const float *const *>(near_ + 0x38);
    for (unsigned i = 0; ids && r2 && i < n && i < 100000; ++i)
      if (ids[i] == id) {
        o.listed = true;
        o.radius = sqrtf(r2[i]);
        break;
      }
    return true;
  } VE_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

// What the game itself does when a light is added to or taken from the object.
bool rebuild(uintptr_t base) { // SEH only
  VE_TRY {
    const uint8_t *m = *reinterpret_cast<const uint8_t *const *>(base + kManagerPtrRva);
    uint8_t *own = m ? holderAt(base, *reinterpret_cast<const unsigned *>(m + 0x48)) : nullptr;
    uint8_t *rec = own ? reinterpret_cast<RecordFn>(base + kRecordRva)(*reinterpret_cast<const unsigned *>(own + 0x9C)) : nullptr;
    if (!rec) return false;
    rec[0x59] |= 2;
    reinterpret_cast<RebuildFn>(base + kRebuildRva)(own);
    return true;
  } VE_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

bool chainKnown(uintptr_t base) {
  static int s_can = -1;
  if (s_can < 0) {
    s_can = g_installed && base && same(base + kRecordRva, kRecordBytes) && same(base + kRebuildRva, kRebuildBytes) &&
            same(base + kFocusRva, kFocusBytes);
    if (!s_can) game::log("lights: the steps to the light can't be read");
  }
  return s_can == 1;
}

std::string chainText(uintptr_t base) {
  Chain c{};
  if (!chainKnown(base) || !chain(base, c)) return "steps unknown";
  char b[320];
  snprintf(b, sizeof(b), "steps: model %d, near list %d (within %.0f m, focus %.1f m away), marked near %d, %u built, %u in the world, "
           "alpha %u, flags %08X, %u lights in the scene",
           c.model, c.listed, c.radius, c.focusAway, c.marked, c.built, c.placed, c.alpha, c.flags, c.scene);
  return b;
}

GAME_ABI void beginDetour(int32_t *manager) {
  if (!g_asked.exchange(false)) return g_begin(manager); // Photo Studio's own
  *manager = 0;
  g_presets(manager);
  g_live.store(true);
}

GAME_ABI bool isPhotoDetour(int state) {
  if (state == 2) return true;
  if (g_live.load(std::memory_order_relaxed) && reinterpret_cast<uintptr_t>(_ReturnAddress()) == g_litBack) return true;
  if (!g_lamp.load(std::memory_order_relaxed) || reinterpret_cast<uintptr_t>(_ReturnAddress()) != g_lampBack) return false;
  g_lampDrawn.fetch_add(1, std::memory_order_relaxed);
  return true;
}

void hookLamp(const vise_host_api_v1 *host, uintptr_t base) {
  vise_status_t st = VISE_ERR_UNAVAILABLE;
  if (same(base + kLampCallRva, kLampCallBytes)) {
    g_lampBack = base + kLampCallRva + 5;
    g_litBack = base + kLitBackRva;
    vise_hook_desc_v1 d{};
    d.size = sizeof(d);
    d.target_rva = kIsPhotoRva;
    d.detour = reinterpret_cast<void *>(&isPhotoDetour);
    d.original = reinterpret_cast<void **>(&g_isPhoto);
    d.expected = kIsPhotoBytes;
    d.expected_len = sizeof(kIsPhotoBytes);
    st = placeHook(host, &d, &g_lampHook);
  }
  g_lampReady = st == VISE_OK;
  if (!g_lampReady) game::log("lights: the game's lamp can't be shown (%s)", vise_status_name(st));
}

} // namespace

bool lampReady() { return g_lampReady; }
void lamp(bool on) { g_lamp.store(on, std::memory_order_relaxed); }
unsigned lampFrames() { return g_lampDrawn.load(std::memory_order_relaxed); }

bool ready() {
  if (g_installed) return true;
  const vise_host_api_v1 *host = viseHost();
  const uintptr_t base = reinterpret_cast<uintptr_t>(getGameBase());
  vise_status_t st = VISE_ERR_UNAVAILABLE;
  if (canHook(host) && base && same(base + kPresetsRva, kPresetsBytes)) {
    g_presets = reinterpret_cast<ManagerFn>(base + kPresetsRva);
    vise_hook_desc_v1 d{};
    d.size = sizeof(d);
    d.target_rva = kBeginRva;
    d.detour = reinterpret_cast<void *>(&beginDetour);
    d.original = reinterpret_cast<void **>(&g_begin);
    d.expected = kBeginBytes;
    d.expected_len = sizeof(kBeginBytes);
    st = placeHook(host, &d, &g_hook);
  }
  g_installed = st == VISE_OK;
  if (g_installed) {
    game::log("lights: photo mode will be kept out");
    hookLamp(host, base);
  }
  else if (!g_told) game::log("lights: not used, photo mode can't be kept out (%s)", vise_status_name(st));
  g_told = true;
  return g_installed;
}

void start() {
  g_live.store(false);
  g_asked.store(true);
  nat::activateLights();
}

bool keepHolder(const Vector3 &p) {
  static int s_can = -1;
  const uintptr_t base = reinterpret_cast<uintptr_t>(getGameBase());
  if (s_can < 0) {
    s_can = g_installed && base && same(base + kAttachRva, kAttachBytes) && same(base + kDeleteRva, kDeleteBytes);
    if (!s_can) game::log("lights: what they hang on can't be made again");
  }
  static ULONGLONG s_next = 0; // now and then at most, should it be gone again at once
  if (!s_can || GetTickCount64() < s_next) return false;
  const Holder h = holder(base);
  const float dx = h.x - p.x, dy = h.y - p.y, dz = h.z - p.z, off = sqrtf(dx * dx + dy * dy + dz * dz);
  if (h.there && off <= kHolderFar) return false;
  s_next = GetTickCount64() + 500;
  const bool done = attachAgain(base);
  static int s_told = 0;
  if (s_told++ < 30) {
    if (h.there) game::log("lights: what they hang on was %.0f m away; %s", off, done ? "made again here" : "it couldn't be made again");
    else game::log("lights: what they hang on was gone; %s", done ? "made again here" : "it couldn't be made again");
  }
  return done;
}

bool mend(bool off) {
  static ULONGLONG s_since = 0, s_next = 0;
  static int s_told = 0;
  const uintptr_t base = reinterpret_cast<uintptr_t>(getGameBase());
  if (!chainKnown(base)) return false;
  Chain c{};
  const bool good = !chain(base, c) || (c.built && c.placed == c.built);
  const ULONGLONG now = GetTickCount64();
  if (good || off) s_since = 0;
  if (good || off) return false;
  if (!s_since) s_since = now;
  if (now - s_since < 700 || now < s_next) return false; // the game gets the time to do it itself
  s_next = now + 2000;
  const std::string before = s_told < 12 ? chainText(base) : std::string();
  const bool done = rebuild(base);
  if (s_told++ < 12) {
    game::log("lights: nothing was built to give light. %s", before.c_str());
    game::log("lights: %s. %s", done ? "had the game build them" : "the game couldn't build them", chainText(base).c_str());
  }
  return done;
}

// The lights share one object in the world, and without it nothing is lit.
std::string describe() {
  Look l{};
  if (!g_installed || !look(reinterpret_cast<uintptr_t>(getGameBase()), l)) return "the manager can't be read";
  const uintptr_t base = reinterpret_cast<uintptr_t>(getGameBase());
  const Holder h = holder(base);
  char b[256];
  snprintf(b, sizeof(b), "manager state %d, %u lights, %s (%08X) at %.1f %.1f %.1f, alpha %d, %u people lit", l.state, l.lights,
           h.there ? "in the world" : "NOT in the world", l.entity, h.x, h.y, h.z, h.alpha, l.peds);
  std::string s = b;
  s += "; " + chainText(base);
  Lit lit[5];
  const int n = litNow(base, lit, 5);
  if (n <= 0) s += n < 0 ? "; the scene's lights can't be read" : "; none of them in the scene's list";
  for (int i = 0; i < n; ++i) {
    snprintf(b, sizeof(b), "; in the scene (of %d): asked %.2f, came to %.3f, reach %.1f, alpha %u, state %02X, flags %08X, result %02X",
             lit[i].listed, lit[i].asked, lit[i].came, lit[i].reach, lit[i].alpha, lit[i].state, lit[i].flags, lit[i].result);
    s += b;
  }
  return s;
}

bool live() { return g_live.load(); }

// A request still waiting stays the editor's, so it can't start photo mode later.
void stop() { g_live.store(false); }

} // namespace ve::lightpass
