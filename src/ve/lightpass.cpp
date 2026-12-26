// ViceEditor - keeping the game's photo lights away from the replayed people (see lightpass.h).
#include "lightpass.h"
#include "game.h"
#include "vise.h"

#include <atomic>
#include <cstdint>

const vise_host_api_v1 *viseHost();

namespace ve::lightpass {
namespace {

// Called with true when the lights become ready and false when they are
// switched off (1.0.2.1); checked against its first bytes.
constexpr uint64_t kPassRva = 0x023619A0u;
constexpr uint8_t kPassBytes[16] = {0x56, 0x57, 0x48, 0x83, 0xEC, 0x28, 0x8A, 0x05,
                                    0x6C, 0x4C, 0xC7, 0x07, 0x48, 0x8B, 0x3D, 0xDD};
using PassFn = void (*)(bool on);
PassFn g_original = nullptr;
vise_handle_t g_hook{};
std::atomic<bool> g_ours{false}, g_skipped{false};
bool g_installed = false, g_told = false;

void detour(bool on) {
  if (on && g_ours.load()) {
    g_skipped.store(true);
    return;
  }
  // Undone only when it was done: a skipped start has a skipped end.
  if (!on && g_skipped.exchange(false)) return;
  g_original(on);
}

} // namespace

bool ready() {
  if (g_installed) return true;
  const vise_host_api_v1 *host = viseHost();
  vise_status_t st = VISE_ERR_UNAVAILABLE;
  if (host && host->abi_minor >= 6 && host->register_hook) {
    vise_hook_desc_v1 d{};
    d.size = sizeof(d);
    d.target_rva = kPassRva;
    d.detour = reinterpret_cast<void *>(&detour);
    d.original = reinterpret_cast<void **>(&g_original);
    d.expected = kPassBytes;
    d.expected_len = sizeof(kPassBytes);
    st = host->register_hook(host->ctx, &d, &g_hook);
  }
  g_installed = st == VISE_OK;
  if (g_installed) game::log("lights: the change to everyone's animation will be skipped");
  else if (!g_told) game::log("lights: kept off, the change to everyone's animation can't be skipped (%s)", vise_status_name(st));
  g_told = true;
  return g_installed;
}

void ours(bool on) { g_ours.store(on); }

} // namespace ve::lightpass
