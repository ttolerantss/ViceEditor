// ViceEditor - Photo Studio's lights without photo mode (see lightpass.h).
#include "lightpass.h"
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
using IsPhotoFn = bool (*)(int state);
IsPhotoFn g_isPhoto = nullptr;
vise_handle_t g_lampHook{};
uintptr_t g_lampBack = 0;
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
constexpr unsigned kNoHolder = 0x1FFFFu;
constexpr float kHolderFar = 100.f;
using DeleteFn = void (*)(unsigned handle);
using ManagerFn = void (*)(int32_t *manager);
ManagerFn g_begin = nullptr, g_presets = nullptr;
vise_handle_t g_hook{};
std::atomic<bool> g_asked{false}, g_live{false};
bool g_installed = false, g_told = false;

bool same(uintptr_t at, const uint8_t *bytes) {
  __try {
    return memcmp(reinterpret_cast<const void *>(at), bytes, 16) == 0;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

struct Look { int state; unsigned lights, entity, peds; };
bool look(uintptr_t base, Look &o) { // SEH only: no destructors
  __try {
    const uint8_t *m = *reinterpret_cast<const uint8_t *const *>(base + kManagerPtrRva);
    if (!m) return false;
    o = {*reinterpret_cast<const int *>(m), *reinterpret_cast<const unsigned *>(m + 0x24),
         *reinterpret_cast<const unsigned *>(m + 0x48), *reinterpret_cast<const unsigned *>(m + 0x3C)};
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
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
  __try {
    const uint8_t *m = *reinterpret_cast<const uint8_t *const *>(base + kManagerPtrRva);
    const uint8_t *o = m ? holderAt(base, *reinterpret_cast<const unsigned *>(m + 0x48)) : nullptr;
    if (!o) return h;
    // Meters within a 32 m cell, and the cell's two numbers in the last four bytes.
    const float *p = reinterpret_cast<const float *>(o + 0x70);
    const int16_t *cell = reinterpret_cast<const int16_t *>(o + 0x7C);
    h = {true, p[0] + cell[0] * 32.f, p[1] + cell[1] * 32.f, p[2], o[0x90]};
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    h.there = false;
  }
  return h;
}

bool attachAgain(uintptr_t base) { // SEH only
  __try {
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
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

struct Lit { int listed; float asked, came, reach; unsigned alpha, state, flags, result; };
int litNow(uintptr_t base, Lit *out, int max) { // SEH only. Our lights in the scene's list; -1: can't be read
  __try {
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
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return -1;
  }
}

void beginDetour(int32_t *manager) {
  if (!g_asked.exchange(false)) return g_begin(manager); // Photo Studio's own
  *manager = 0;
  g_presets(manager);
  g_live.store(true);
}

bool isPhotoDetour(int state) {
  if (state == 2) return true;
  if (!g_lamp.load(std::memory_order_relaxed) || reinterpret_cast<uintptr_t>(_ReturnAddress()) != g_lampBack) return false;
  g_lampDrawn.fetch_add(1, std::memory_order_relaxed);
  return true;
}

void hookLamp(const vise_host_api_v1 *host, uintptr_t base) {
  vise_status_t st = VISE_ERR_UNAVAILABLE;
  if (same(base + kLampCallRva, kLampCallBytes)) {
    g_lampBack = base + kLampCallRva + 5;
    vise_hook_desc_v1 d{};
    d.size = sizeof(d);
    d.target_rva = kIsPhotoRva;
    d.detour = reinterpret_cast<void *>(&isPhotoDetour);
    d.original = reinterpret_cast<void **>(&g_isPhoto);
    d.expected = kIsPhotoBytes;
    d.expected_len = sizeof(kIsPhotoBytes);
    st = host->register_hook(host->ctx, &d, &g_lampHook);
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
  if (host && host->abi_minor >= 6 && host->register_hook && base && same(base + kPresetsRva, kPresetsBytes)) {
    g_presets = reinterpret_cast<ManagerFn>(base + kPresetsRva);
    vise_hook_desc_v1 d{};
    d.size = sizeof(d);
    d.target_rva = kBeginRva;
    d.detour = reinterpret_cast<void *>(&beginDetour);
    d.original = reinterpret_cast<void **>(&g_begin);
    d.expected = kBeginBytes;
    d.expected_len = sizeof(kBeginBytes);
    st = host->register_hook(host->ctx, &d, &g_hook);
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
