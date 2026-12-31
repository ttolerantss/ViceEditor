// ViceEditor - explosions while recording (see blasts.h).
#include "blasts.h"
#include "gameabi.h"
#include "seh.h"
#include "game.h"
#include "paths.h"

#include <windows.h>
#include <cstring>

namespace ve::blasts {
namespace {

// IS_EXPLOSION_IN_SPHERE's own search. The list is found by the instruction in it
// that loads its address, so a game update turns this off instead of reading junk.
constexpr uint64_t kSearchRva = 0x025499C0u, kListRva = 0x07645500u;
constexpr uint8_t kSearchBytes[16] = {0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x40, 0xC5,
                                      0xF8, 0x29, 0x74, 0x24, 0x30, 0x48, 0x89, 0xD6};
constexpr size_t kLoadsList = 0x2D; // lea rax, [list]
constexpr uint64_t kObjectRva = 0x004372D0u; // what the ped and vehicle natives turn a handle into an object with
constexpr uint8_t kObjectBytes[16] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x54, 0x56, 0x57,
                                      0x53, 0x48, 0x83, 0xEC, 0x38, 0x48, 0x83, 0x39};
constexpr int kSlots = 32, kOrdinary = 16; // the first 16; then the directed ones

// An explosion (its constructor 0x14251A550, how it goes off 0x141E0A570).
constexpr size_t kOwner = 0x08, kWhat = 0x10, kOn = 0x20, kPos = 0x60, kDir = 0x70, kScale = 0x10EC, kDepth = 0x1108,
                 kNoEffects = 0x1122, kInAir = 0x1123, kWentOff = 0x1131, kEffect = 0x1830, kStamp = 0x1A68;

using ObjectFn = uint8_t *(GAME_ABI *)(const uint64_t *handle16);
ObjectFn g_object = nullptr;
uint8_t *const *g_list = nullptr;
bool g_tried = false;
int g_faults = 0;
struct Seen { uint64_t at = 0; uint32_t stamp = 0; } g_seen[kSlots];

bool same(uintptr_t at, const uint8_t *bytes, size_t n) {
  VE_TRY {
    return memcmp(reinterpret_cast<const void *>(at), bytes, n) == 0;
  } VE_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

bool ready() {
  if (g_tried) return g_list != nullptr;
  g_tried = true;
  if (paths::iniInt("RecordExplosions", 1) != 1) return false;
  const uintptr_t base = reinterpret_cast<uintptr_t>(getGameBase());
  uint8_t load[7] = {0x48, 0x8D, 0x05};
  const int32_t off = int32_t(int64_t(kListRva) - int64_t(kSearchRva + kLoadsList + sizeof(load)));
  memcpy(load + 3, &off, 4);
  if (!base || !same(base + kSearchRva, kSearchBytes, 16) || !same(base + kSearchRva + kLoadsList, load, sizeof(load))) {
    game::log("explosions: this game build differs from 1.0.2.1; clips won't have them");
    return false;
  }
  if (same(base + kObjectRva, kObjectBytes, 16)) g_object = reinterpret_cast<ObjectFn>(base + kObjectRva);
  else game::log("explosions: whose they are can't be told on this game build");
  g_list = reinterpret_cast<uint8_t *const *>(base + kListRva);
  return true;
}

// One slot. SEH only: no objects with destructors. 1 = went off just now, -1 = fault.
int look(int slot, Seen &seen, Blast *b) {
  VE_TRY {
    const uint8_t *x = g_list[slot];
    if (!x) {
      seen = Seen();
      return 0;
    }
    if (!x[kWentOff]) return 0; // still waiting
    const uint32_t stamp = *reinterpret_cast<const uint32_t *>(x + kStamp);
    if (seen.at == uint64_t(x) && seen.stamp == stamp) return 0;
    seen.at = uint64_t(x);
    seen.stamp = stamp;
    b->type = *reinterpret_cast<const uint32_t *>(x);
    memcpy(b->pos, x + kPos, sizeof(b->pos));
    memcpy(b->dir, x + kDir, sizeof(b->dir));
    b->scale = *reinterpret_cast<const float *>(x + kScale);
    b->depth = *reinterpret_cast<const float *>(x + kDepth);
    b->effect = *reinterpret_cast<const uint32_t *>(x + kEffect);
    b->air = x[kInAir] != 0;
    b->unseen = x[kNoEffects] != 0;
    b->directed = slot >= kOrdinary;
    b->owner = *reinterpret_cast<const uint64_t *>(x + kOwner);
    b->what = *reinterpret_cast<const uint64_t *>(x + kWhat);
    b->on = *reinterpret_cast<const uint64_t *>(x + kOn);
    return 1;
  } VE_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { // removed by the game as we read it
    return -1;
  }
}

uint64_t resolve(const uint64_t *handle) {
  VE_TRY {
    return uint64_t(g_object(handle));
  } VE_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
    return 0;
  }
}

bool sane(const Blast &b) {
  if (b.type > 255 || !(fabsf(b.scale) < 1000.f) || !(fabsf(b.depth) < 100000.f)) return false;
  for (float v : b.pos)
    if (!(fabsf(v) < 100000.f)) return false;
  return true;
}

} // namespace

void start() {
  if (!ready()) return;
  for (int i = 0; i < kSlots; ++i) {
    Blast b;
    g_seen[i] = Seen();
    look(i, g_seen[i], &b);
  }
}

int poll(Blast *out, int most) {
  if (!ready()) return 0;
  int n = 0;
  for (int i = 0; i < kSlots && n < most; ++i) {
    Blast b;
    const int r = look(i, g_seen[i], &b);
    if (r < 0 && ++g_faults == 20) {
      game::log("explosions: the game's list couldn't be read 20 times; turned off");
      g_list = nullptr;
      return n;
    }
    if (r <= 0) continue;
    if (sane(b)) out[n++] = b;
    else game::log("explosions: slot %d holds something else (type %u, scale %g); left out", i, b.type, b.scale);
  }
  return n;
}

uint64_t objectOf(const Entity &e) {
  if (!g_object || !e.valid()) return 0;
  const uint64_t handle[2] = {e.a, e.b};
  return resolve(handle);
}

} // namespace ve::blasts
