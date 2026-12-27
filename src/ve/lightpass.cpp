// ViceEditor - Photo Studio's lights without photo mode (see lightpass.h).
#include "lightpass.h"
#include "game.h"
#include "nat.h"
#include "vise.h"

#include <intrin.h>
#include <windows.h>

#include <atomic>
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

// The lights share one entity in the world; its handle is -1 (or its low 17 bits
// all set) while there is none, and then nothing is lit.
std::string describe() {
  Look l{};
  if (!g_installed || !look(reinterpret_cast<uintptr_t>(getGameBase()), l)) return "the manager can't be read";
  char b[160];
  snprintf(b, sizeof(b), "manager state %d, %u lights, %s (%08X), %u people lit", l.state, l.lights,
           (l.entity & 0x1FFFF) == 0x1FFFF ? "NOT in the world" : "in the world", l.entity, l.peds);
  return b;
}

bool live() { return g_live.load(); }

// A request still waiting stays the editor's, so it can't start photo mode later.
void stop() { g_live.store(false); }

} // namespace ve::lightpass
