// ViceEditor - the game's radio (see radio.h).
#include "radio.h"
#include "gameabi.h"
#include "seh.h"
#include "game.h"

#include <cmath>
#include <cstring>

namespace ve::radio {
namespace {

// The game's own helpers (1.0.2.1). Checked by their first bytes; without them
// stations still play, but unnamed and from wherever they are.
struct Fn { uint32_t rva; uint8_t bytes[16]; };
constexpr Fn kStation = {0x009C9040u, {0x56, 0x48, 0x83, 0xEC, 0x20, 0x81, 0xFA, 0x68, 0x35, 0xE2, 0xEB, 0x75, 0x30, 0x48, 0x8B, 0x05}};
constexpr Fn kTrack = {0x00074630u, {0x56, 0x48, 0x83, 0xEC, 0x30, 0x8B, 0x05, 0xF1, 0x44, 0xD9, 0x06, 0x65, 0x48, 0x8B, 0x14, 0x25}};
constexpr Fn kPlace = {0x051D3B90u, {0x56, 0x57, 0x48, 0x83, 0xEC, 0x38, 0xC5, 0xF8, 0x29, 0x74, 0x24, 0x20, 0xC5, 0xFB, 0x10, 0xB1}};
constexpr Fn kLength = {0x04FC4550u, {0x48, 0x83, 0xEC, 0x38, 0xC5, 0xF8, 0x29, 0x74, 0x24, 0x20, 0xC5, 0xFB, 0x10, 0xB1, 0x50, 0x03}};
constexpr uint32_t kRadioRva = 0x0AB5CDF8u; // the radio's one object
// Not checked by bytes: VISE puts its own text in front of it.
constexpr Fn kHasText = {0x01CD5270u, {0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x30, 0x48, 0x8D, 0x3D, 0x3A, 0xF2, 0xE6, 0x08, 0x89, 0xCE}};
constexpr uint32_t kTextRva = 0x0375D280u;

bool same(uintptr_t base, const Fn &f) {
  VE_TRY {
    return memcmp(reinterpret_cast<const void *>(base + f.rva), f.bytes, 16) == 0;
  } VE_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}
uintptr_t base() { return reinterpret_cast<uintptr_t>(getGameBase()); }

bool tracksKnown() {
  static const bool s_ok = base() && same(base(), kStation) && same(base(), kTrack) && same(base(), kPlace) && same(base(), kLength);
  static bool s_told = false;
  if (!s_ok && !s_told) game::log("radio: this game build differs; songs start wherever the station is");
  s_told = true;
  return s_ok;
}

// SEH only.
bool readTrack(uintptr_t b, uint32_t station, double *at, double *length) {
  VE_TRY {
    void *radio = *reinterpret_cast<void **>(b + kRadioRva);
    if (!radio) return false;
    void *st = reinterpret_cast<void *(GAME_ABI *)(void *, uint32_t)>(b + kStation.rva)(radio, station);
    void *track = st ? reinterpret_cast<void *(GAME_ABI *)(void *)>(b + kTrack.rva)(st) : nullptr;
    if (!track) return false;
    *at = reinterpret_cast<double (GAME_ABI *)(void *)>(b + kPlace.rva)(track);
    *length = reinterpret_cast<double (GAME_ABI *)(void *)>(b + kLength.rva)(track);
    return true;
  } VE_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}
bool trackOf(uint32_t station, double &at, double &length) {
  static int s_faults = 0;
  if (!station || !tracksKnown() || s_faults > 2) return false;
  if (!readTrack(base(), station, &at, &length)) { ++s_faults; return false; }
  s_faults = 0;
  return at >= 0.0 && length > 0.0 && length < 1e6;
}

bool readText(uintptr_t b, uint32_t id, char *out, size_t size) {
  VE_TRY {
    uint64_t which = 0xFFFFFFFF00000000ull;
    const char *s = reinterpret_cast<const char *(GAME_ABI *)(uint64_t *, uint32_t, bool)>(b + kTextRva)(&which, id, true);
    if (!s) return false;
    size_t n = 0;
    for (; n + 1 < size && s[n]; ++n) {
      if (uint8_t(s[n]) < 0x20) return false;
      out[n] = s[n];
    }
    out[n] = 0;
    return n > 0 && n + 1 < size;
  } VE_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

constexpr uint64_t kTuned = 0x54A9D57ABE784094ull, kCurrent = 0x383462BD52AD0E50ull, kSong = 0x2698153DBC2B0B9Aull;

} // namespace

std::string textOf(uint32_t id) {
  static const bool s_ok = base() && same(base(), kHasText);
  if (!id || !s_ok || !vh::invoke<bool>(0x8BA6C1B45C849525ull, id)) return ""; // DOES_TEXT_LABEL_EXIST
  char b[96];
  return readText(base(), id, b, sizeof(b)) ? std::string(b) : std::string();
}

const std::vector<Station> &stations() {
  static std::vector<Station> s_list;
  static bool s_asked = false;
  if (s_asked) return s_list;
  s_asked = true;
  const int n = vh::invoke<int>(0xAF1FE2180E9DF134ull); // GET_NUM_UNLOCKED_RADIO_STATIONS
  for (int i = 0; i < n && i < 64; ++i) {
    Station s;
    s.id = vh::invoke<uint32_t>(0xFB9357464D7135EAull, i); // GET_RADIO_STATION_NAME
    if (!s.id) continue;
    uint32_t info[8] = {};
    vh::invoke<void>(0x677FF584DDFB6EF5ull, s.id, reinterpret_cast<uint64_t>(info)); // _GET_RADIO_STATION_INFO
    for (uint32_t id : {info[1], s.id, info[2], info[3], info[4]})
      if (s.name.empty()) s.name = textOf(id);
    game::log("radio: station %d is %08X \"%s\" (%08X %08X %08X %08X)", i, s.id, s.name.c_str(), info[1], info[2], info[3], info[4]);
    if (s.name.empty()) s.name = "Station " + std::to_string(s_list.size() + 1);
    s_list.push_back(s);
  }
  game::log("radio: %d stations", int(s_list.size()));
  return s_list;
}

std::string nameOf(uint32_t station) {
  for (const Station &s : stations())
    if (s.id == station) return s.name;
  return "Unknown Station";
}

uint32_t stationOf(const Entity &who) { return vh::invoke<uint32_t>(kCurrent, who); }
float loudness(const Entity &who) { return vh::invoke<float>(0x93D7D93C96518E53ull, who); }

bool playing(const Entity &who, Moment &out) {
  if (!nat::exists(who) || !nat::radioOn(who)) return false;
  out.station = stationOf(who);
  if (!out.station) out.station = vh::invoke<uint32_t>(kTuned, who);
  if (!out.station) return false;
  out.song = vh::invoke<uint32_t>(kSong, who);
  double at, length;
  if (trackOf(out.station, at, length)) out.at = at, out.length = length;
  return true;
}

bool tune(const Entity &who, uint32_t station) {
  // The settings scripts hand to _PUSH_ENTITY_RADIO_OVERRIDE, as 0x141976F80
  // reads them from +8 on: whose they are (8, as scripts), the station, three
  // other ways to choose one (none), and 1, 1 = switch on, as _TURN_ENTITY_RADIO_ON.
  alignas(16) uint8_t s[0x40] = {};
  const uint32_t v[9] = {8, station, 0, 0, 0, 1, 1, 0xFFFFFFFFu, 0xFFFFFFFFu};
  memcpy(s + 8, v, sizeof(v));
  s[8 + 0x24] = s[8 + 0x27] = s[8 + 0x28] = 1; // what the game starts from (0x1414E4890)
  const bool ok = vh::invoke<int>(0x334FA1E99A0A0520ull, who, reinterpret_cast<uint64_t>(s)) & 1;
  if (!nat::radioOn(who)) nat::radio(who, true);
  return ok;
}

void release(const Entity &who) {
  if (!nat::exists(who)) return;
  nat::radio(who, false);
  vh::invoke<int>(0xA39D75E25DCB8010ull, who); // _REMOVE_ENTITY_RADIO_OVERRIDE
}

bool skipTo(uint32_t station, const Moment &m) {
  double at = 0, length = 0;
  const bool known = trackOf(station, at, length);
  const bool sameTrack = known && m.at >= 0.0 && fabs(length - m.length) < 0.02;
  const bool ok = sameTrack && (vh::invoke<int>(0xB5F36A8274590B89ull, station, float(m.at)) & 1); // _SKIP_RADIO_CURRENT_TRACK_TO_TIME
  game::log("radio: recorded %.1f s into a track of %.1f s; the station is %.1f s into one of %.1f s: %s", m.at, m.length, at, length,
            ok ? "put back there" : sameTrack ? "it wouldn't go back" : "another one, left as it is");
  return ok;
}

} // namespace ve::radio
