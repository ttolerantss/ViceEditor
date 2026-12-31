// ViceEditor - the natives ViceEditor calls, by their 64-bit ids.
//
// Ids come from external/vicehook/inc/natives.h (generated from the ScriptHook VI
// NativeDB, CC BY 4.0) and VISE's verified table (docs/natives-verified-1.0.2.1.md).
// A few generated prototypes there have wrong argument types (GET_ENTITY_SPEED_VECTOR
// takes an entity, not a vector), so ViceEditor calls through these wrappers.
#pragma once
#include "game.h"
#include "seh.h"
#include "nativecaller.h"

#include <cstring>
#include <vector>

namespace ve::nat {

// ---- Entities ----
inline Vector3 coords(Entity e) { return vh::invoke<Vector3>(0x6C660BB25792A0F9ull, e, FALSE); }
inline Vector3 rotation(Entity e) { return vh::invoke<Vector3>(0x3CD34B701F635079ull, e, 2); } // GET_ENTITY_ROTATION (game units; see game::rotationDeg)
inline Vector3 velocity(Entity e) { return vh::invoke<Vector3>(0x95BE623A0D24F67Eull, e, FALSE); } // world-space
inline uint64_t model(Entity e) { return vh::invoke<uint64_t>(0x6DEF2C9A2589560Cull, e); }
inline bool exists(Entity e) { return game::exists(e); }
inline void setCoords(Entity e, const Vector3 &p) {
  vh::invoke<void>(0x53E25C7ADC65CCAEull, e, p, FALSE, FALSE, FALSE, 0.0f);
}
inline void setRotation(Entity e, const Vector3 &r) { vh::invoke<void>(0x0121BBE16337CEB2ull, e, r, 2, FALSE); }
inline void setVelocity(Entity e, const Vector3 &v) { vh::invoke<void>(0x91692E90E3664484ull, e, v); }
inline void freeze(Entity e, bool on) { vh::invoke<void>(0x294E68AB82610485ull, e, on ? TRUE : FALSE); }
inline void collision(Entity e, bool on) { vh::invoke<void>(0xF6BAC47309907DF6ull, e, on ? TRUE : FALSE, FALSE, TRUE); }
inline void visible(Entity e, bool on) { vh::invoke<void>(0x37B27ED0E86B4B03ull, e, on ? TRUE : FALSE); }
inline void alpha(Entity e, int a) { vh::invoke<void>(0xE2618458F20896D4ull, e, a, FALSE); }
inline void invincible(Entity e, bool on) { vh::invoke<void>(0x3BD903475A3C78C9ull, e, on ? TRUE : FALSE); }
inline void gravity(Entity e, bool on) { vh::invoke<void>(0x5EF7C058F31248D7ull, e, on ? TRUE : FALSE); }
inline void missionEntity(Entity e) { vh::invoke<void>(0xF7D1A79123E63D77ull, e, TRUE, TRUE); }
// DELETE_ENTITY takes a POINTER to the 16-byte reference (VISE entity-lifecycle notes).
inline void remove(Entity &e) {
  if (!exists(e)) return;
  missionEntity(e);
  alignas(16) Entity cell = e;
  vh::invoke<void>(0x42E65B68B32C7387ull, reinterpret_cast<uint64_t>(&cell));
  e = Entity{};
}

// ---- Peds and vehicles ----
inline bool inAnyVehicle(Entity ped) { return vh::invoke<BOOL>(0xE2DA35F466854298ull, ped, FALSE, FALSE, FALSE) != 0; }
inline Entity vehicleOf(Entity ped) { return vh::invoke<Entity>(0xE5D157829F6B52FEull, ped); } // GET_VEHICLE_PED_IS_USING
inline Entity pedInSeat(Entity veh, int seat) { return vh::invoke<Entity>(0x8F49AC9944BF22DDull, veh, seat); }
inline void putPedInVehicle(Entity ped, Entity veh, int seat) { vh::invoke<void>(0x61E3F9C208A4F29Dull, ped, veh, seat); }
inline void ragdoll(Entity ped, bool on) { vh::invoke<void>(0xA95AB1D54ED7C88Full, ped, on ? TRUE : FALSE); }
inline void blockEvents(Entity ped, bool on) { vh::invoke<void>(0x9268240B607556B2ull, ped, on ? TRUE : FALSE); }
inline void warpOut(Entity ped) { vh::invoke<void>(0x834CDF67555CB075ull, ped); } // CLEAR_PED_TASKS_IMMEDIATELY
inline void exitVehicleNow(Entity ped) { vh::invoke<void>(0x44C88ED01F49E127ull, ped); } // _WARP_PED_OUT_OF_VEHICLE
inline void clearTasks(Entity ped) { vh::invoke<void>(0xE9500D321E10C3EDull, ped, TRUE, TRUE); }
inline void engineOn(Entity veh, bool on) { vh::invoke<void>(0x3465D18749B305EBull, veh, on ? TRUE : FALSE, TRUE, TRUE); }
inline void vehicleLights(Entity veh, int mode) { vh::invoke<void>(0x6AD351829D60F5F1ull, veh, mode); } // 0 normal 1 off 2 on
inline void steerBias(Entity veh, float v) { vh::invoke<void>(0x1611B03C7B2551EEull, veh, v); }
inline void indicators(Entity veh, bool left, bool on) { vh::invoke<void>(0x1561A233A564614Aull, veh, left ? TRUE : FALSE, on ? TRUE : FALSE); }


// ---- Nearby entities ----
// GET_PED_NEARBY_PEDS / _VEHICLES write a pointer to a script array into
// out[0]: u32 count at +0x08, u32 element size at +0x10, 16-byte entity
// references from +0x28. Reach is about 50-66 m around a real player. The
// array is reclaimed at the next wait: copy it in the same tick.
// (VISE docs/re-deep/entity-lifecycle-1.0.2.1.md)
inline uint32_t copyScriptArray(uint64_t arrPtr, Entity *out, uint32_t cap) { // SEH only: no destructors
  VE_TRY {
    const uint8_t *a = reinterpret_cast<const uint8_t *>(arrPtr);
    uint32_t count = *reinterpret_cast<const uint32_t *>(a + 0x08);
    uint32_t size = *reinterpret_cast<const uint32_t *>(a + 0x10);
    if (size != 0x10 || count > 512) return 0;
    if (count > cap) count = cap;
    memcpy(out, a + 0x28, size_t(count) * 0x10);
    return count;
  } VE_EXCEPT(1) {
    return 0;
  }
}
inline std::vector<Entity> scriptArray(uint64_t arrPtr, size_t cap) {
  std::vector<Entity> v;
  if (!arrPtr) return v;
  Entity raw[512]; // with a few clips' stand-ins about, there can be well over 64
  uint32_t n = copyScriptArray(arrPtr, raw, uint32_t(cap < 512 ? cap : 512));
  for (uint32_t i = 0; i < n; ++i)
    if (raw[i].valid()) v.push_back(raw[i]);
  return v;
}
inline std::vector<Entity> nearbyPeds(Entity ped, size_t cap = 512) {
  alignas(16) uint64_t out[2] = {0, 0};
  vh::invoke<void>(0x8173B594DC070A03ull, ped, reinterpret_cast<uint64_t>(out), -1);
  return scriptArray(out[0], cap);
}
inline bool isAnimal(Entity ped) { return vh::invoke<BOOL>(0x0BAB99D665EFF0E3ull, ped) != 0; } // GET_IS_ANIMAL
inline std::vector<Entity> nearbyVehicles(Entity ped, size_t cap = 512) {
  alignas(16) uint64_t out[2] = {0, 0};
  vh::invoke<void>(0x05DEF27D30079634ull, ped, reinterpret_cast<uint64_t>(out));
  return scriptArray(out[0], cap);
}

// ---- World ----
inline int clockHours() { return vh::invoke<int>(0x3D4E6E6637D30DF7ull); }
inline int clockMinutes() { return vh::invoke<int>(0x47DC2440B1E9DDCEull); }
inline void setClock(int h, int m, int s) { vh::invoke<void>(0x04D21127C5AD3A60ull, h, m, s, FALSE); }
inline void pauseClock(bool on) { vh::invoke<void>(0x6D40C881B2E5A6F3ull, on ? TRUE : FALSE, FALSE); }
inline uint32_t weather() { return vh::invoke<uint32_t>(0x4358CD16B414BD51ull); } // GET_PREV_WEATHER_TYPE_HASH_NAME
inline void timeScale(float s) { vh::invoke<void>(0xAF7AB7A9697D509Full, s); }
inline void focusAt(const Vector3 &p) { vh::invoke<void>(0x99BABF1DDA091077ull, p, game::vec(0, 0, 0)); }
inline void clearFocus() { vh::invoke<void>(0x1B6C104179335083ull); }
inline void clearArea(const Vector3 &p, float r) { vh::invoke<void>(0x15882A4EC477D569ull, p, r, 0); }
inline void densityThisFrame(float peds, float vehicles) {
  vh::invoke<void>(0x20E10293D13ADD21ull, peds);                 // SET_PED_DENSITY_MULTIPLIER_THIS_FRAME
  vh::invoke<void>(0x5E3FC76785AA9EBCull, peds);                 // SET_SCENARIO_PED_DENSITY_MULTIPLIER_THIS_FRAME
  vh::invoke<void>(0x03D84ECC9F9C8B14ull, vehicles);             // SET_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME
  vh::invoke<void>(0x6F1E15F3E06E2BBBull, vehicles);             // SET_RANDOM_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME
  vh::invoke<void>(0xC729E2B501205689ull, vehicles);             // SET_PARKED_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME
}
// A point light for this frame (r,g,b 0..255).
inline void light(const Vector3 &p, int r, int g, int b, float range, float intensity) {
  vh::invoke<void>(0xF206D80B2D261FB3ull, p, r, g, b, range, intensity);
}

// ---- HUD (no ReShade needed) ----
// HUD::_SET_HUD_ENABLED writes the global HUD flag; MAP::_SET_SHOW_MINIMAP_OVERRIDE
// hides the minimap (DISPLAY_HUD / DISPLAY_RADAR are gone from this build).
// Both verified in VISE docs/natives-verified-1.0.2.1.md; photo_mode_director.luau
// (VISE examples) uses the pair for its Clean Hide HUD. Re-assert every frame:
// game scripts turn them back on.
// The 1.0.2.1 native map has no DISPLAY_HUD / HIDE_HUD_AND_RADAR_THIS_FRAME (0xE517...
// is _SET_IDENTITY_DISCOVERY_BLOCKED there, not a HUD switch): only the minimap override.
inline void gameHud(bool visible) { vh::invoke<void>(0xA1EA197B49682366ull, visible ? TRUE : FALSE); }
// Everything we know of that hides the game's HUD, every frame while the
// editor is open: the HUD enable flag (HUD::_SET_HUD_ENABLED; VISE's photo
// mode director uses it with the minimap override), the minimap override, and
// GRAPHICS::_SET_PHOTO_MODE_ACTIVE_THIS_FRAME, the stamp the game's own photo
// mode sets each frame (its reader is not traced: an experiment, ini
// PhotoModeFlag=0 turns it off). The game's scripts turn the HUD back on, so
// once is not enough.
inline void hideHudThisFrame(bool photoModeFlag) {
  vh::invoke<void>(0xE51744387071BD00ull, FALSE); // HUD::_SET_HUD_ENABLED
  gameHud(false);
  if (photoModeFlag) vh::invoke<void>(0x21A3A4042A77F3DCull); // GRAPHICS::_SET_PHOTO_MODE_ACTIVE_THIS_FRAME
}

// ---- Vehicle customisation (1.0.2.1 has no SET_VEHICLE_MOD / COLOURS: it
// fits "mod items", paint included; VISE re-shards/vehicles-customization) ----
// _GET_MOD_ITEMS_ON_VEHICLE(veh, &out) writes a pointer to a script array
// into out[0], as the nearby lists do: u32 count at +0x08, u32 element size
// at +0x10, elements from +0x28, the item hash in the low 4 bytes of each.
// About 140 items per car (paint, livery, wheels, tint, plate, parts). Copy
// it in the same tick. (VISE docs/re-deep/vehicles-driving-traffic-1.0.2.1.md)
// out[0] must start at 0: a non-zero cell is taken for an array to fill, which
// is how a first try with a flat buffer crashed the game.
inline uint32_t copyItemArray(uint64_t arrPtr, uint32_t *out, uint32_t cap) { // SEH only: no destructors
  VE_TRY {
    const uint8_t *a = reinterpret_cast<const uint8_t *>(arrPtr);
    uint32_t count = *reinterpret_cast<const uint32_t *>(a + 0x08);
    uint32_t size = *reinterpret_cast<const uint32_t *>(a + 0x10);
    if (size < 4 || size > 32 || count > 2048) return 0;
    if (count > cap) count = cap;
    for (uint32_t i = 0; i < count; ++i) out[i] = *reinterpret_cast<const uint32_t *>(a + 0x28 + size_t(i) * size);
    return count;
  } VE_EXCEPT(1) {
    return 0;
  }
}
inline std::vector<uint32_t> modItems(Entity veh) {
  alignas(16) uint64_t out[2] = {0, 0};
  vh::invoke<void>(0xA94B764BC661FD57ull, veh, reinterpret_cast<uint64_t>(out));
  std::vector<uint32_t> items;
  if (!out[0]) return items;
  static uint32_t raw[2048];
  uint32_t n = copyItemArray(out[0], raw, 2048);
  for (uint32_t i = 0; i < n; ++i)
    if (raw[i]) items.push_back(raw[i]);
  return items;
}
inline void addModItem(Entity veh, uint32_t item) { vh::invoke<void>(0xF8D9720AB9633C40ull, veh, item, FALSE); }
inline void removeModItem(Entity veh, uint32_t item) { vh::invoke<void>(0xBAF45734DD937C4Eull, veh, item); }
inline void preloadModItem(uint32_t item) { vh::invoke<void>(0x813BB26FB97959B2ull, item); }

// Vehicle condition (signatures: openrage natives-gta6-merged, VISE vehicle docs).
inline int doorCount(Entity veh) { return vh::invoke<int>(0x187C68171888220Cull, veh); }
inline float doorAngle(Entity veh, int d) { return vh::invoke<float>(0x098A5D55219FEBD4ull, veh, d); }
inline void doorControl(Entity veh, int d, int speed, float angle) {
  vh::invoke<void>(0x457EB1302A80EF14ull, veh, d, speed, angle);
}
inline void doorShut(Entity veh, int d, bool instantly) { vh::invoke<void>(0xE02F15F695C3DB46ull, veh, d, instantly ? TRUE : FALSE); }
inline void doorOpen(Entity veh, int d) { vh::invoke<void>(0x5B98DBEDAAF31C6Dull, veh, d, FALSE, TRUE); } // wide, at once
inline bool doorBroken(Entity veh, int d) { return vh::invoke<BOOL>(0xFD52CBFD168644A9ull, veh, d) != 0; }
inline void breakDoor(Entity veh, int d) { vh::invoke<void>(0x5E39287F699930DFull, veh, d, TRUE); }
inline bool windowIntact(Entity veh, int w) { return vh::invoke<BOOL>(0xC1FA4ED3F186EF59ull, veh, w) != 0; }
inline void smashWindow(Entity veh, int w) { vh::invoke<void>(0x6E20D1C36CF323AEull, veh, w); }
inline void removeWindow(Entity veh, int w) { vh::invoke<void>(0xEA0D220E8BA0EA5Dull, veh, w); } // gone, no shards
inline bool tyreBurst(Entity veh, int i) { return vh::invoke<BOOL>(0x0522993D57192214ull, veh, i, FALSE) != 0; }
inline void burstTyre(Entity veh, int i) { vh::invoke<void>(0x7EBEF0D1E7E88C8Dull, veh, i, FALSE, 1000.0f); }
inline float dirt(Entity veh) { return vh::invoke<float>(0x08DEC77710F86AAAull, veh); }
inline void setDirt(Entity veh, float v) { vh::invoke<void>(0x116EA2F58A73CB9Full, veh, v < 0 ? 0.f : (v > 1 ? 1.f : v)); }
inline void vehicleFixed(Entity veh) { vh::invoke<void>(0x562E51A9867EED7Dull, veh); }
// Crashes on a car with no driver (VISE vehicles-driving-traffic section 5): check first.
inline float steeringAngle(Entity veh) { return vh::invoke<float>(0x44C7D18B3358FD04ull, veh); }
inline bool sirenOn(Entity veh) { return vh::invoke<BOOL>(0x2BD8340A7E0612F6ull, veh) != 0; }
inline void setSiren(Entity veh, bool on) { vh::invoke<void>(0xBF8DB1700AE93DC1ull, veh, on ? TRUE : FALSE); }

// Weapons.
inline uint32_t currentWeapon(Entity ped) {
  uint64_t cell = 0;
  vh::invoke<BOOL>(0x465FE2ABC5781BB4ull, ped, reinterpret_cast<uint64_t>(&cell), 0, FALSE);
  return uint32_t(cell);
}
inline bool hasWeapon(Entity ped, uint32_t w) { return vh::invoke<BOOL>(0x770BD74372134FD0ull, ped, w, 0, FALSE) != 0; }
inline void equipWeapon(Entity ped, uint32_t w) {
  vh::invoke<void>(0xAB6883F352096D4Dull, ped, w, TRUE, 0, FALSE, FALSE, 0);
}
// Fires the weapon in the ped's hand through the game's own fire code (muzzle
// flash, sound, impacts, broken glass), from its muzzle to a point. Read from
// 1.0.2.1: ped, point, BOOL, launch speed (-1 = the weapon's), attach point (0 =
// the hand), range (-1 = the weapon's). Does nothing when that isn't a gun.
inline Entity shootAt(Entity ped, const Vector3 &to) {
  return vh::invoke<Entity>(0xEAAB194FB3A80D82ull, ped, to, FALSE, -1.0f, 0, -1.0f);
}
// A bullet with no gun: for shooters who don't hold what they were recorded with.
inline void bulletBetween(const Vector3 &from, const Vector3 &to, uint32_t weapon, Entity owner) {
  vh::invoke<void>(0x389F90D37989AB34ull, from, to, 25, TRUE, weapon, owner, TRUE, -1.0f, FALSE);
}
inline void endlessClip(Entity ped, bool on) { vh::invoke<void>(0x494358BE0455E1F9ull, ped, on ? TRUE : FALSE); }
inline int wantedLevel(Entity player) { return vh::invoke<int>(0xF6740262543ACD06ull, player); }
inline void clearWanted(Entity player) { vh::invoke<void>(0x6D738559B1B46693ull, player); }
inline void policeIgnore(Entity player, bool on) { vh::invoke<void>(0x3CDC5451252F7504ull, player, on ? TRUE : FALSE); }
// What a line from a to b hits first (world, vehicles, objects). False: nothing.
inline bool probe(const Vector3 &a, const Vector3 &b, Entity ignore, Vector3 &hit) {
  int h = vh::invoke<int>(0x5CE1AA79C886F927ull, a, b, 1 | 2 | 16 | 256, ignore, 4);
  alignas(16) uint64_t did[2] = {}, end[2] = {}, normal[2] = {}, what[2] = {};
  uint32_t state = vh::invoke<uint32_t>(0xAEF704E212175383ull, h, reinterpret_cast<uint64_t>(did), reinterpret_cast<uint64_t>(end),
                                        reinterpret_cast<uint64_t>(normal), reinterpret_cast<uint64_t>(what), FALSE);
  if (state != 2 || !(did[0] & 0xFF)) return false;
  float p[3];
  memcpy(p, end, sizeof(p));
  hit = game::vec(p[0], p[1], p[2]);
  return p[0] != 0.f || p[1] != 0.f;
}
// Where this ped's last bullet landed. False: nowhere yet.
inline bool lastImpact(Entity ped, float out[3]) {
  alignas(16) float v[8] = {};
  if (!vh::invoke<BOOL>(0x6C87037D8038A882ull, ped, reinterpret_cast<uint64_t>(v))) return false;
  for (int i = 0; i < 3; ++i) out[i] = v[i];
  return v[0] != 0.f || v[1] != 0.f;
}
inline bool bloody(Entity ped) { return vh::invoke<BOOL>(0xE63EAC6E775AA9B4ull, ped) != 0; }
inline bool shooting(Entity ped) { return vh::invoke<BOOL>(0x32F80E5ECB9E97D7ull, ped) != 0; }

// Vehicle light groups and the engine (VISE vehicle-paints-cosmetics 5.1).
inline bool lightGroupOn(Entity veh, uint32_t group) { return vh::invoke<BOOL>(0x67AB7A0838693A63ull, veh, group) != 0; }
inline void setLightGroup(Entity veh, uint32_t group, bool on) {
  vh::invoke<void>(0x322DBCF7D628E999ull, veh, group, on ? TRUE : FALSE, 0, 0);
}
inline void releaseLightGroup(Entity veh, uint32_t group) { // back to the game's own control
  vh::invoke<void>(0xE4DD7ADCA161102Bull, veh, group, FALSE, 0, 0);
}
// Burnouts. natives.h has SET_VEHICLE_BURNOUT under 0x59D3075D3CDA5945: that one
// sets another bit (the real one is 0x7DC679BC88D6D0F1). The query reads bit 2 at +0xFC.
inline bool inBurnout(Entity veh) { return vh::invoke<BOOL>(0x03F9F3B7C0AFD657ull, veh) != 0; }
// Particle effects. Names are hashes; the pack ("core") must be loaded, and is
// chosen again before each start.
inline bool fxLoaded(uint32_t pack) { return vh::invoke<BOOL>(0x6EC70A299A448D0Dull, pack) != 0; }
inline void fxRequest(uint32_t pack) { vh::invoke<void>(0x43F2B1700D4DCAC4ull, pack); }
inline int fxOnEntity(uint32_t pack, uint32_t fx, Entity e, const Vector3 &offset, const Vector3 &turn, float scale) {
  vh::invoke<void>(0x3DCB22ED5EF24F80ull, pack);
  return vh::invoke<int>(0x5841BD5608DDAE5Full, fx, e, offset, turn, scale, FALSE, FALSE, FALSE, FALSE, 0);
}
inline bool fxExists(int fx) { return vh::invoke<BOOL>(0x9E1770D5622A500Aull, fx) != 0; }
inline void fxStop(int fx) { vh::invoke<void>(0xF774ECC4DD68F0C5ull, fx, FALSE); }
inline void fxEvolve(int fx, uint32_t evo, float v) { vh::invoke<void>(0x4F05327FC98B0C76ull, fx, evo, v, FALSE); }
// Where it sits and faces on what it was started on.
inline void fxOffsets(int fx, const Vector3 &offset, const Vector3 &turn) { vh::invoke<void>(0x36B017C42C5B56A0ull, fx, offset, turn); }
// The ground right below a point, and its material (a name's hash). False: none.
inline bool groundMaterial(const Vector3 &at, float &z, uint32_t &material) {
  alignas(16) uint64_t gz[2] = {}, mat[2] = {}, flags[2] = {};
  if (!vh::invoke<BOOL>(0x004F7197441A49C1ull, at, 1, 0, reinterpret_cast<uint64_t>(gz), reinterpret_cast<uint64_t>(mat),
                        reinterpret_cast<uint64_t>(flags)))
    return false;
  memcpy(&z, gz, 4);
  memcpy(&material, mat, 4);
  return true;
}
// Tyre marks: the game's script trail uses decal 0x1DFEF7EF of its wheel effects
// (data/effects/vfxwheelinfo). One trail at a time; points 0.1 to 10 m apart.
inline void skidStart(float width) { vh::invoke<void>(0x08FF8E6019BAF963ull, width); }
inline void skidPoint(const Vector3 &p, float strength) { vh::invoke<void>(0x4867B623E50FD1C3ull, p, strength); }
inline void skidEnd() { vh::invoke<void>(0xFBAD8EC050374802ull); }
inline void decalsRemove(const Vector3 &p, float r) { vh::invoke<void>(0xFD6FD4BF7921A605ull, p, r); }
inline int boneNamed(Entity e, uint32_t name) { return vh::invoke<int>(0x3893EDB145357016ull, e, name); }
inline Vector3 bonePosition(Entity e, int bone) { return vh::invoke<Vector3>(0xCB97E35A7D305AF1ull, e, bone); }
inline bool engineRunning(Entity veh) { return vh::invoke<BOOL>(0xD33613CFE552CF8Aull, veh) != 0; }

// ---- Ped looks (outfit collections; VISE docs/re-deep/wardrobe-ped-models
// and core/include/vise/outfit_*.hpp, model_outfits.hpp) ----
// A collection holds { u32 item, u32 variant } pairs. Copy a ped's look into
// one, read the pairs with VISE::_GET_OUTFIT_COLLECTION_ITEM; to dress a ped,
// insert them into a new one, load it with VISE::_LOAD_OUTFIT_COLLECTION, wait
// for its request, and apply that to the ped. A collection only takes clothes
// the game has loaded: VISE::_REQUEST_MODEL_OUTFIT loads the model outfit the
// ped wore first.
constexpr uint64_t kViseOutfitItem = 0x564953454F434931ull;   // "VISEOCI1" (i32,i32->u64)
constexpr uint64_t kViseLoadOutfit = 0x564953454F434C31ull;   // "VISEOCL1" (i32->b)
constexpr uint64_t kViseModelOutfit = 0x564953454D4F5231ull;  // "VISEMOR1" (u64,u32->h)
inline bool collectionValid(uint32_t c) { return (c & 0xFFFF) != 0xFFFF; }
inline uint32_t equippedOutfit(Entity ped) { return vh::invoke<uint32_t>(0xC876053467457493ull, ped); }
inline uint32_t newOutfitCollection() { return vh::invoke<uint32_t>(0xF3C87E2F9F2FF6B1ull); }
inline void releaseOutfitCollection(uint32_t c) { vh::invoke<void>(0x8D7FC24751107432ull, c); }
// Both end in the copy at 0x01AD8E10, which has three modes: 0 = only the managed
// kits (body, head, hair), 1 = only clothes, 2 = everything. 0xC4A66B60B1AB2291
// ("copy appearance") is mode 0: a ped dressed from it is naked.
inline bool copyLookToCollection(Entity ped, uint32_t c) { return vh::invoke<BOOL>(0xB50C7619AE6B8700ull, ped, c) != 0; }
inline bool copyBodyToCollection(Entity ped, uint32_t c) { return vh::invoke<BOOL>(0xC4A66B60B1AB2291ull, ped, c) != 0; }
inline uint64_t outfitItem(uint32_t c, int i) { return vh::invoke<uint64_t>(kViseOutfitItem, c, i); }
inline bool insertOutfitItem(uint32_t c, uint64_t pair) { return vh::invoke<BOOL>(0x702229C7017811F7ull, c, pair) != 0; }
inline bool loadOutfitCollection(uint32_t c) { return vh::invoke<BOOL>(kViseLoadOutfit, c) != 0; }
inline Entity collectionLookRequest(uint32_t c) { return vh::invoke<Entity>(0xAFA09F8BEEEE7FB7ull, c); }
inline Entity requestModelOutfit(uint64_t model, uint32_t outfit) { return vh::invoke<Entity>(kViseModelOutfit, model, outfit); }
inline bool outfitRequestLoaded(const Entity &r) { return vh::invoke<BOOL>(0xFCB8DFE9665755DBull, r) != 0; }
inline void releaseOutfitRequest(const Entity &r) { vh::invoke<void>(0x73D9CF64D8561193ull, r); }
inline bool applyLookToPed(Entity ped, const Entity &r) { return vh::invoke<BOOL>(0x33E80177B03DA5B6ull, ped, r, FALSE) != 0; }
// A ped's whole look (body, hair and clothes) as item/variant pairs; bodyOnly leaves out the clothes.
inline std::vector<uint64_t> pedLook(Entity ped, bool bodyOnly = false) {
  std::vector<uint64_t> items;
  uint32_t c = newOutfitCollection();
  if (!collectionValid(c)) return items;
  if (bodyOnly ? copyBodyToCollection(ped, c) : copyLookToCollection(ped, c))
    for (int i = 0; i < 512; ++i) {
      uint64_t it = outfitItem(c, i);
      if (!it) break;
      items.push_back(it);
    }
  releaseOutfitCollection(c);
  return items;
}

// ---- Photo Studio lights: the game's managed lights (GRAPHICS::, light
// manager records of 0x90 bytes; ragetools/vi-natives notes and VISE
// re-shards/hud-ui-camera, graphics-script-tasks). The game's photo flow:
// activate once, add a light, give it a preset (copies type, shape, colour,
// brightness), then position, direction, colour (0..1), falloff, intensity
// (the preset's brightness x the slider). Remove each, deactivate at the end.
inline void enableLightsForPed(Entity ped) { vh::invoke<void>(0xC69645F312B47851ull, ped); }  // Photo Studio calls these for the player
inline void disableLightsForPed(Entity ped) { vh::invoke<void>(0xE9017602FFA7F6F6ull, ped); }
inline void activateLights() { vh::invoke<void>(0x8A1A5522F534D835ull); }
inline int addLight() { return int(vh::invoke<uint32_t>(0x11368BCD95E31E73ull)); }
inline void removeLight(int id) { vh::invoke<uint32_t>(0xF29380B47E3A6801ull, id); }
inline int lightPresetCount() { return int(vh::invoke<uint32_t>(0x93E605BB2CA1AE3Full)); }
inline float lightPresetMax(int preset) { return vh::invoke<float>(0xF4B208C4B724634Bull, uint32_t(preset) & 0xFF); }
inline void lightPreset(int id, int preset) { vh::invoke<void>(0x0321DB0FF7E8A7FEull, id, preset); }
inline void lightPos(int id, const Vector3 &p) { vh::invoke<void>(0x6DE1B7DFF88BCCBEull, id, p); }
inline void lightDir(int id, const Vector3 &d) { vh::invoke<void>(0xC0BACCE30B51C3D2ull, id, d); }
inline void lightColour(int id, const Vector3 &rgb01) { vh::invoke<void>(0x35C71FAC24C9D519ull, id, rgb01); }
inline void lightIntensity(int id, float v) { vh::invoke<void>(0x30C8ED8D2018A988ull, id, v); }
inline void lightFalloff(int id, float v) { vh::invoke<void>(0x7EB0DE33FDE2E64Eull, id, v); }
inline void lightShadows(int id, bool on) { vh::invoke<void>(0xFD87F42BFDE69021ull, id, on ? TRUE : FALSE); }
inline void lightVisible(int id, bool on) { vh::invoke<void>(0xE998671F8936516Full, id, on ? TRUE : FALSE); }
// Added after the light-crash research (docs/camera-replay/photo-studio-lights.md, sections 2 and 6).
// Activation loads the presets asynchronously: wait for lightpass::live() before any preset getter,
// and clamp the preset index, because those getters check neither null nor bounds.
inline int lightPresetCurve(int preset) { return vh::invoke<int>(0x97A19F4DC914609Bull, uint32_t(preset) & 0xFF); }
inline bool lightPresetAreaScaled(int preset) { return vh::invoke<BOOL>(0xE3CE3A8A20411C7Bull, uint32_t(preset) & 0xFF) != 0; }
inline float lightAreaHeight(int id) { return vh::invoke<float>(0x0C1B0CE52D9F9DE1ull, id); }
inline float lightAreaWidth(int id) { return vh::invoke<float>(0xB2CAE6886EA68034ull, id); }
inline void lightTangent(int id, const Vector3 &t) { vh::invoke<void>(0x36689205015F57C6ull, id, t); }
inline void lightMovingShadows(int id, bool on) { vh::invoke<void>(0x8472E3D7B337BF50ull, id, on ? TRUE : FALSE); }
inline float easingLerp(int curve, float t, float a, float b) { return vh::invoke<float>(0x1D77FD96640D7676ull, curve, t, a, b); }
inline void lightType(int id, int type) { vh::invoke<void>(0x878AF648126F5AA0ull, id, uint32_t(type) & 0xFF); }
inline void lightAreaHeightSet(int id, float m) { vh::invoke<void>(0x96E1A749575028DDull, id, m); }
inline void lightAreaWidthSet(int id, float m) { vh::invoke<void>(0xF01696A418381024ull, id, m); }
inline void spotInner(int id, float rad) { vh::invoke<void>(0x58ED5B3D7759DB80ull, id, rad); }
inline void spotOuter(int id, float rad) { vh::invoke<void>(0x7F915646B0FA53CAull, id, rad); }
inline float spotInnerGet(int id) { return vh::invoke<float>(0x31E7474CF5A25DACull, id); }
inline float spotOuterGet(int id) { return vh::invoke<float>(0xFCF65A8A1F781AF0ull, id); }
inline void rectHorizontal(int id, float rad) { // left and right always together, as the game does
  vh::invoke<void>(0x68AB1A770D784686ull, id, rad);
  vh::invoke<void>(0xBC6DD5B70B37AD93ull, id, rad);
}
inline void rectVertical(int id, float rad) { // bottom and top
  vh::invoke<void>(0x83F2E001054E1B01ull, id, rad);
  vh::invoke<void>(0xDCB62106D19F9F6Eull, id, rad);
}
inline float rectHorizontalGet(int id) { return vh::invoke<float>(0xEF7E0783BE5A240Bull, id); }
inline float rectVerticalGet(int id) { return vh::invoke<float>(0x4A845CCF34305926ull, id); }
inline float lightFalloffGet(int id) { return vh::invoke<float>(0x67EC1C807B7699DBull, id); }
inline Vector3 lightColourGet(int id) { return vh::invoke<Vector3>(0xE8F471CCECC1DDA3ull, id); } // 0..1
// The lamp Photo Studio shows where the chosen light is: the game draws it itself, in the
// world, for the light picked here (-1 none) while editing is on.
inline void lightEditing(bool on) { vh::invoke<void>(0x6FA839AEDCE7E1F0ull, on ? TRUE : FALSE); }
inline void lightPicked(int id) { vh::invoke<void>(0x52D6F505B13A14A4ull, id); }
inline uint32_t lightPresetTitle(int preset) { return vh::invoke<uint32_t>(0x8869149D210074DDull, uint32_t(preset) & 0xFF); }

// ---- Player ----
inline bool radioOn(Entity veh) { return vh::invoke<int>(0x2D6C7D8A73506B74ull, veh, TRUE) & 1; } // _GET_ENTITY_RADIO_IS_ON
inline void radio(Entity veh, bool on) { // _TURN_ENTITY_RADIO_ON / _OFF
  vh::invoke<int>(on ? 0x31B01D2DA84EFE7Bull : 0xE762788D92177600ull, veh, FALSE);
}
inline int playerId() { return vh::invoke<int>(0xBE0F39BFDF49C015ull); }                 // PLAYER_ID
inline bool playerControlOn() { return vh::invoke<bool>(0xBF3072E0CFFAE89Eull, playerId()); } // IS_PLAYER_CONTROL_ON
inline void playerControl(bool on) {                                                     // SET_PLAYER_CONTROL
  vh::invoke<void>(0xD9EE36D7A7D55161ull, playerId(), on ? TRUE : FALSE, 0);
}
// DISABLE_CONTROL_ACTION(pad, action hash, FALSE), as VISE's UI kit calls it.
inline void disableControl(int pad, uint32_t action) { vh::invoke<void>(0xF863094301664992ull, pad, action, FALSE); }

// Gameplay actions switched off for a frame: the phone, weapons, movement,
// vehicle controls, wheels. List from VISE's scripts/lib/ui_kit_game.luau
// (MIT, (c) letilav0), traced on 1.0.2.1. SET_PLAYER_CONTROL alone left the
// phone working, and VODKA's own pad path (PlayStation pads) passes our
// XInput block.
inline void blockGameplayThisFrame() {
  static const uint32_t kActions[] = {
      0x4CF871D0, 0x0F39B3D4, 0x972F8D1E, 0xE8342FF2, 0x580C4473, 0xF1301666, 0xAC4BD4F1, 0xD9D0E1C0,
      0x8FFC75D6, 0xCEFD9220, 0x07CE1E61, 0xF84FA74F, 0xB2F377E8, 0xE30CD707, 0xDE794E3E, 0xDB096B85,
      0x06052D11, 0x7DCA9C75, 0xB73BCA77, 0xF19BE385, 0x9469BE68, 0xCEE12B50, 0xD0842EDF, 0xF78D7337,
      0x7F8D09B8, 0x9959A6F0, 0xF8982F00, 0xF63A17F9, 0x26A18F47, 0x09A92B8B, 0xF6BB7378, 0x424BD2D2,
      0xFEFAB9B4, 0x63A0D258, 0x65D24C98, 0x22E0F7E7, 0x9785CE13, 0x889A626F, 0x4D8FB4C1, 0xFDA83190};
  for (uint32_t a : kActions) disableControl(0, a);
}

// ---- Camera ----
inline void camMotionBlur(int cam, float v) { vh::invoke<void>(0x9BE7E061BA0276ECull, cam, v); }
inline void camDof(int cam, const void *params) { vh::invoke<void>(0x0B0E404D1B486BA1ull, cam, reinterpret_cast<uint64_t>(params)); } // lens::CamDof
// Undoes _SET_CAM_DOF_PARAMS: the camera keeps those until told.
inline void camDofClear(int cam) { vh::invoke<void>(0x2CF00221E03938D8ull, cam); }
inline void camFocusDistance(int cam, float m) { vh::invoke<void>(0xE48A98CDEE0CD449ull, cam, m); }
// Photo Studio's Focus Guide: the game tints what is in and out of focus.
inline void focusGuide(bool on) { vh::invoke<void>(0x644F42ECD6C19481ull, on ? 1 : 0); }
inline bool focusGuideOn() { return vh::invoke<int>(0x81CF99FFBB51FFFDull) & 1; }
inline void focusGuideStyle() { // as Photo Studio starts it: whites at 0.2 and 0.4, softness 0.02
  alignas(16) float s[12] = {1, 1, 1, 0.2f, 1, 1, 1, 0.4f, 0.02f, 0, 0, 0};
  vh::invoke<void>(0x120682EEA28614CEull, reinterpret_cast<uint64_t>(s));
}
inline void camNearClip(int cam, float m) { vh::invoke<void>(0x8D59EC9B56DBFD7Dull, cam, m); }
inline void camFarClip(int cam, float m) { vh::invoke<void>(0x09CFDEEEA1CD7E84ull, cam, m); }
// More detail farther off, for this frame: how far each level of detail reaches (1 = as set in the game).
inline void lodScaleThisFrame(float s) { vh::invoke<void>(0x903D65451CCA559Aull, s); }
inline Vector3 renderedCamCoord() { return vh::invoke<Vector3>(0x13D4BE90ACAD1FDAull); }
inline Vector3 renderedCamRot() { return vh::invoke<Vector3>(0x7A22D9359FD97A42ull, 2); }
inline float renderedCamFov() { return vh::invoke<float>(0xE1AF7095FB508868ull); }

// ---- VISE custom natives (VISE core; ids are ASCII tags) ----
constexpr uint64_t kViseCreatePed = 0x5649534550454431ull;      // "VISEPED1" VISE::_CREATE_PED (u64,v3,f32->i32)
constexpr uint64_t kViseCreateVehicle = 0x5649534543525631ull;  // "VISECRV1" VISE::_CREATE_VEHICLE
constexpr uint64_t kViseTcvSet = 0x5649534554435631ull;         // "VISETCV1" (u32 var, f32 -> b)
constexpr uint64_t kViseTcvClear = 0x5649534554435630ull;       // "VISETCV0" (u32 var -> b)
constexpr uint64_t kViseTcvGet = 0x5649534554435647ull;         // "VISETCVG" (u32 var -> f32)

inline bool tcvSet(uint32_t var, float v) { return vh::invoke<int>(kViseTcvSet, var, v) != 0; }
inline bool tcvClear(uint32_t var) { return vh::invoke<int>(kViseTcvClear, var) != 0; }
inline float tcvGet(uint32_t var) { return vh::invoke<float>(kViseTcvGet, var); }

// JOAAT32, lower-cased (timecycle variable names, weather, AnimPostFX).
constexpr uint32_t joaat(const char *s) {
  uint32_t h = 0;
  for (; *s; ++s) {
    char c = *s;
    if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    h += uint8_t(c);
    h += h << 10;
    h ^= h >> 6;
  }
  h += h << 3;
  h ^= h >> 11;
  h += h << 15;
  return h;
}

} // namespace ve::nat
