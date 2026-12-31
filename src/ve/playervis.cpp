// ViceEditor - showing the player's character again for certain (see playervis.h).
#include "playervis.h"
#include "gameabi.h"
#include "seh.h"
#include "game.h"
#include "nat.h"

#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace ve::playervis {
namespace {

constexpr uint64_t kPedRva = 0x0526E340u, kRecordRva = 0x051CCAF0u, kRemoveRva = 0x019D0A70u;
constexpr uint8_t kPedBytes[16] = {0x56, 0x48, 0x83, 0xEC, 0x20, 0xE8, 0x86, 0x8F, 0x1C, 0xFB, 0x48, 0x85, 0xC0, 0x74, 0x1E, 0x48};
constexpr uint8_t kRecordBytes[16] = {0x41, 0x56, 0x56, 0x57, 0x55, 0x53, 0x48, 0x8B, 0x15, 0xAB, 0xEC, 0x77, 0x05, 0x8B, 0x82, 0x48};
constexpr uint8_t kRemoveBytes[16] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x48};
constexpr uint32_t kNativeReason = 0x48391B87u;
constexpr int kNativeList = 3, kLists = 8, kMax = 64;

using PedFn = void *(GAME_ABI *)(const uint64_t *handle16);
using RecordFn = uint8_t *(GAME_ABI *)(void *ped);
using RemoveFn = void (GAME_ABI *)(uint8_t *lists, int list, uint64_t key);
PedFn g_ped = nullptr;
RecordFn g_record = nullptr;
RemoveFn g_remove = nullptr;
bool g_tried = false, g_off = false;

struct Entry { int list; uint64_t key; }; // key: script | reason << 32
Entry g_before[kMax];
int g_beforeCount = 0;
bool g_begun = false, g_hid = false;

bool same(uintptr_t at, const uint8_t *bytes) {
  VE_TRY {
    return memcmp(reinterpret_cast<const void *>(at), bytes, 16) == 0;
  } VE_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

bool ready() {
  if (g_tried) return g_remove && !g_off;
  g_tried = true;
  uintptr_t base = reinterpret_cast<uintptr_t>(getGameBase());
  if (!base || !same(base + kPedRva, kPedBytes) || !same(base + kRecordRva, kRecordBytes) || !same(base + kRemoveRva, kRemoveBytes)) {
    game::log("player: this game build differs from 1.0.2.1; hides are only undone by the native");
    return false;
  }
  g_ped = reinterpret_cast<PedFn>(base + kPedRva);
  g_record = reinterpret_cast<RecordFn>(base + kRecordRva);
  g_remove = reinterpret_cast<RemoveFn>(base + kRemoveRva);
  return true;
}

// SEH only in these two: no objects with destructors. -1 = no record or a fault.
int read(const uint64_t *handle, Entry *out, int cap, uint8_t **lists) {
  VE_TRY {
    void *ped = g_ped(handle);
    uint8_t *rec = ped ? g_record(ped) : nullptr;
    if (!rec) return -1;
    *lists = rec + 0x10;
    int n = 0;
    for (int l = 0; l < kLists; ++l) {
      const uint8_t *head = *lists + 8 + size_t(l) * 16;
      uint32_t groups = *reinterpret_cast<const uint32_t *>(head);
      const uint8_t *table = *reinterpret_cast<uint8_t *const *>(head + 8);
      if (!groups || !table) continue;
      if (groups > 256 || (groups & (groups - 1))) return -1; // not the layout we know
      for (uint32_t g = 0; g < groups; ++g)
        for (int i = 0; i < 16; ++i) {
          const uint8_t *grp = table + size_t(g) * 0x90;
          uint64_t key = *reinterpret_cast<const uint64_t *>(grp + 0x10 + i * 8);
          if (grp[i] != uint8_t((key >> 32) & 0x7F) || !key) continue; // empty (0x80), or not an entry
          if (n < cap) out[n++] = {l, key};
        }
    }
    return n;
  } VE_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
    return -1;
  }
}
bool remove(uint8_t *lists, uint64_t key) {
  VE_TRY {
    g_remove(lists, kNativeList, key);
    return true;
  } VE_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

} // namespace

void begin() {
  g_beforeCount = 0;
  g_begun = false;
  Entity p = game::playerPed();
  if (!p.valid() || !ready()) return;
  const uint64_t h[2] = {p.a, p.b};
  uint8_t *lists = nullptr;
  int n = read(h, g_before, kMax, &lists);
  if (n < 0) return;
  g_beforeCount = n;
  g_begun = true;
}

void hide(const Entity &player) {
  g_hid = true;
  nat::visible(player, false);
}

void show(const Entity &player) {
  nat::visible(player, true);
  if (!g_hid || !g_begun || !player.valid() || !ready()) return;
  const uint64_t h[2] = {player.a, player.b};
  Entry now[kMax];
  uint8_t *lists = nullptr;
  int n = read(h, now, kMax, &lists);
  if (n < 0) return;
  int taken = 0;
  for (int i = 0; i < n; ++i) {
    if (now[i].list != kNativeList || uint32_t(now[i].key >> 32) != kNativeReason) continue; // the game's own reasons stay
    bool old = false;
    for (int k = 0; k < g_beforeCount && !old; ++k) old = g_before[k].list == now[i].list && g_before[k].key == now[i].key;
    if (old) continue;
    if (!remove(lists, now[i].key)) {
      g_off = true;
      game::log("player: taking back a hide faulted; turned off for this run");
      return;
    }
    ++taken;
  }
  g_hid = false;
  if (taken) game::log("player: %d hides left by other scripts' turns taken back", taken);
}

void logState(const char *when) {
  Entity p = game::playerPed();
  if (!p.valid()) return;
  std::string why;
  if (ready()) {
    const uint64_t h[2] = {p.a, p.b};
    Entry now[kMax];
    uint8_t *lists = nullptr;
    int n = read(h, now, kMax, &lists);
    if (n < 0) why = " (hide lists not readable)";
    for (int i = 0; i < n; ++i) {
      char b[64];
      snprintf(b, sizeof(b), "%s list %d script %08X reason %08X", i ? "," : "; hidden by", now[i].list, uint32_t(now[i].key),
               uint32_t(now[i].key >> 32));
      why += b;
    }
  }
  game::log("player: %s, visible %d, in a car %d%s", when, int(ENTITY::IS_ENTITY_VISIBLE(p)), int(nat::inAnyVehicle(p)), why.c_str());
}

} // namespace ve::playervis
