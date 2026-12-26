// ViceEditor - Photo Studio's lights without photo mode (see lightpass.h).
#include "lightpass.h"
#include "game.h"
#include "nat.h"
#include "vise.h"

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <cstring>

const vise_host_api_v1 *viseHost();

namespace ve::lightpass {
namespace {

// 1.0.2.1, both checked against their first bytes. Begin runs on the first frame
// after a request, with the light manager (its first field: 0 off, 1 asked for,
// 2 photo mode). Presets fetches what the light presets use.
constexpr uint64_t kBeginRva = 0x02361930u, kPresetsRva = 0x02361A20u;
constexpr uint8_t kBeginBytes[16] = {0x56, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x89, 0xCE,
                                     0xC7, 0x01, 0x02, 0x00, 0x00, 0x00, 0xE8, 0x2D};
constexpr uint8_t kPresetsBytes[16] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54,
                                       0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x48};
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

void beginDetour(int32_t *manager) {
  if (!g_asked.exchange(false)) return g_begin(manager); // Photo Studio's own
  *manager = 0;
  g_presets(manager);
  g_live.store(true);
}

} // namespace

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
  if (g_installed) game::log("lights: photo mode will be kept out");
  else if (!g_told) game::log("lights: not used, photo mode can't be kept out (%s)", vise_status_name(st));
  g_told = true;
  return g_installed;
}

void start() {
  g_live.store(false);
  g_asked.store(true);
  nat::activateLights();
}

bool live() { return g_live.load(); }

// A request still waiting stays the editor's, so it can't start photo mode later.
void stop() { g_live.store(false); }

} // namespace ve::lightpass
