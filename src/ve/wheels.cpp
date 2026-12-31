// ViceEditor - turning a replayed car's wheels (see wheels.h).
#include "wheels.h"
#include "gameabi.h"
#include "seh.h"
#include "game.h"
#include "paths.h"

#include <windows.h>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace ve::wheels {
namespace {

constexpr uint64_t kVehicleFromHandleRva = 0x00D35050u; // what the vehicle natives use
constexpr uint8_t kVehicleFromHandleBytes[16] = {0x56, 0x48, 0x83, 0xEC, 0x20, 0xE8, 0x76, 0x22,
                                                 0x70, 0xFF, 0x48, 0x85, 0xC0, 0x74, 0x1E, 0x48};
constexpr uint64_t kWheelsOfRva = 0x0515D910u;
constexpr uint8_t kWheelsOfBytes[16] = {0x89, 0xC8, 0x25, 0x00, 0x00, 0x3E, 0x00, 0x3D,
                                        0x00, 0x00, 0x04, 0x00, 0x75, 0x3A, 0x81, 0xE1};
constexpr size_t kComponentId = 0x9C, kWheelCount = 0x94, kWheelArray = 0x98, kWheelState = 0x1188, kWheelAngle = 0x1280,
                 kWheelRadius = 0x1290, kWheelWidth = 0x1298, kStateSpin = 0x14, kSpring = 0x1180, kSpringTravel = 0x30, kSpringUp = 0x80, kTouching = 0xA0;

using VehicleFromHandleFn = uint8_t *(GAME_ABI *)(const uint64_t *handle16);
using WheelsOfFn = uint8_t *(GAME_ABI *)(uint32_t id);
VehicleFromHandleFn g_vehicleOf = nullptr;
WheelsOfFn g_wheelsOf = nullptr;
bool g_tried = false, g_off = false;

bool same(uintptr_t at, const uint8_t *bytes) {
  VE_TRY {
    return memcmp(reinterpret_cast<const void *>(at), bytes, 16) == 0;
  } VE_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

bool ready() {
  if (g_tried) return g_vehicleOf && !g_off;
  g_tried = true;
  if (paths::iniInt("SpinWheels", 1) != 1) return false;
  uintptr_t base = reinterpret_cast<uintptr_t>(getGameBase());
  if (!base || !same(base + kVehicleFromHandleRva, kVehicleFromHandleBytes) || !same(base + kWheelsOfRva, kWheelsOfBytes)) {
    game::log("wheels: this game build differs from 1.0.2.1; wheels won't turn in clips");
    return false;
  }
  g_vehicleOf = reinterpret_cast<VehicleFromHandleFn>(base + kVehicleFromHandleRva);
  g_wheelsOf = reinterpret_cast<WheelsOfFn>(base + kWheelsOfRva);
  return true;
}

struct Seen { int count = 0, set = 0; float radius = 0, angle = 0, spin = 0; };

// SEH only: no objects with destructors in here. -1 = fault.
int apply(const uint64_t *handle, float travel, float speed, Seen *seen) {
  VE_TRY {
    uint8_t *veh = g_vehicleOf(handle);
    if (!veh) return 0;
    uint8_t *w = g_wheelsOf(*reinterpret_cast<uint32_t *>(veh + kComponentId));
    if (!w) return 0;
    int n = *reinterpret_cast<int *>(w + kWheelCount);
    uint8_t **list = *reinterpret_cast<uint8_t ***>(w + kWheelArray);
    if (n < 1 || n > 32 || !list) return 0;
    seen->count = n;
    for (int i = 0; i < n; ++i) {
      uint8_t *wheel = list[i];
      if (!wheel) continue;
      float r = *reinterpret_cast<float *>(wheel + kWheelRadius);
      float *angle = reinterpret_cast<float *>(wheel + kWheelAngle);
      // Not a wheel as we know it: leave it alone.
      if (!(r > 0.05f && r < 3.0f) || !(fabsf(*angle) < 3.2f)) continue;
      uint8_t *state = *reinterpret_cast<uint8_t **>(wheel + kWheelState);
      if (!seen->set) {
        seen->radius = r;
        seen->angle = *angle;
        if (state) seen->spin = *reinterpret_cast<float *>(state + kStateSpin);
      }
      *angle = remainderf(-travel / r, 6.28318531f);
      if (state) *reinterpret_cast<float *>(state + kStateSpin) = speed / r;
      ++seen->set;
    }
    return seen->set;
  } VE_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
    return -1;
  }
}

// Reads (angle null) or writes each wheel. SEH only. Wheels handled, -1 = fault.
int each(const uint64_t *handle, const float *angle, float *spin) {
  VE_TRY {
    uint8_t *veh = g_vehicleOf(handle);
    if (!veh) return 0;
    uint8_t *w = g_wheelsOf(*reinterpret_cast<uint32_t *>(veh + kComponentId));
    if (!w) return 0;
    int n = *reinterpret_cast<int *>(w + kWheelCount), done = 0;
    uint8_t **list = *reinterpret_cast<uint8_t ***>(w + kWheelArray);
    if (n < 1 || n > 32 || !list) return 0;
    for (int i = 0; i < n && i < kMaxWheels; ++i) {
      uint8_t *wheel = list[i];
      if (!wheel) continue;
      float r = *reinterpret_cast<float *>(wheel + kWheelRadius), *now = reinterpret_cast<float *>(wheel + kWheelAngle);
      if (!(r > 0.05f && r < 3.0f) || !(fabsf(*now) < 3.2f)) continue;
      uint8_t *state = *reinterpret_cast<uint8_t **>(wheel + kWheelState);
      if (!state) continue;
      float *s = reinterpret_cast<float *>(state + kStateSpin);
      if (angle) {
        *now = remainderf(angle[i], 6.28318531f);
        *s = spin[i];
      } else {
        spin[i] = *s;
      }
      ++done;
    }
    return done;
  } VE_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
    return -1;
  }
}
struct SpringSeen { int wheels = 0; float up = 0, travel = 0; int touching = 0; };
// Reads (want null) or writes. SEH only. Wheels handled, -1 = fault.
int springs(const uint64_t *handle, const Springs *want, Springs *out, SpringSeen *seen) {
  VE_TRY {
    uint8_t *veh = g_vehicleOf(handle);
    uint8_t *w = veh ? g_wheelsOf(*reinterpret_cast<uint32_t *>(veh + kComponentId)) : nullptr;
    if (!w) return 0;
    int n = *reinterpret_cast<int *>(w + kWheelCount), done = 0;
    uint8_t **list = *reinterpret_cast<uint8_t ***>(w + kWheelArray);
    if (n < 1 || n > 32 || !list) return 0;
    for (int i = 0; i < n && i < kMaxWheels; ++i) {
      uint8_t *wheel = list[i];
      uint8_t *spring = wheel ? *reinterpret_cast<uint8_t **>(wheel + kSpring) : nullptr;
      if (!spring) continue;
      const float travel = *reinterpret_cast<float *>(spring + kSpringTravel);
      float *up = reinterpret_cast<float *>(wheel + kSpringUp);
      if (!(travel > 0.f && travel < 2.f) || !(up[0] >= 0.f && up[0] < 2.f) || !(up[1] >= 0.f && up[1] < 2.f)) continue;
      if (!done) *seen = {n, up[0], travel, *reinterpret_cast<int *>(wheel + kTouching)};
      for (int k = 0; k < 2; ++k) {
        if (out) out->up[i][k] = up[k];
        if (want) up[k] = want->up[i][k] < travel ? want->up[i][k] : travel;
      }
      ++done;
    }
    return done;
  } VE_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
    return -1;
  }
}
bool g_noSprings = false;
int springsOf(const Entity &vehicle, const Springs *want, Springs *out, SpringSeen *seen) {
  if (!vehicle.valid() || g_noSprings || !ready()) return 0;
  const uint64_t handle[2] = {vehicle.a, vehicle.b};
  const int r = springs(handle, want, out, seen);
  if (r < 0) {
    g_noSprings = true;
    game::log("wheels: reading a car's suspension faulted; left alone for this run");
  }
  return r;
}
float sizeOf(const uint64_t *handle, size_t field) {
  VE_TRY {
    uint8_t *veh = g_vehicleOf(handle);
    uint8_t *w = veh ? g_wheelsOf(*reinterpret_cast<uint32_t *>(veh + kComponentId)) : nullptr;
    uint8_t **list = w && *reinterpret_cast<int *>(w + kWheelCount) > 0 ? *reinterpret_cast<uint8_t ***>(w + kWheelArray) : nullptr;
    if (!list || !list[0]) return 0.f;
    const float r = *reinterpret_cast<float *>(list[0] + field);
    return r > 0.05f && r < 3.0f ? r : 0.f;
  } VE_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
    return 0.f;
  }
}
int eachOf(const Entity &vehicle, const float *angle, float *spin) {
  if (!vehicle.valid() || !ready()) return 0;
  const uint64_t handle[2] = {vehicle.a, vehicle.b};
  int r = each(handle, angle, spin);
  if (r < 0) {
    g_off = true;
    game::log("wheels: reading a car's wheels faulted; turned off for this run");
    return 0;
  }
  return r;
}

} // namespace

bool readSprings(const Entity &vehicle, Springs &out) {
  SpringSeen s;
  if (springsOf(vehicle, nullptr, &out, &s) <= 0) return false;
  static ULONGLONG s_next = 0;
  if (GetTickCount64() >= s_next) {
    s_next = GetTickCount64() + 10000;
    game::log("wheels: recording; the first is up %.3f of %.3f m, touching %d", s.up, s.travel, s.touching);
  }
  return true;
}
bool setSprings(const Entity &vehicle, const Springs *want) {
  SpringSeen s;
  static float s_last = -1.f; // what we wrote last: is it still there a frame later?
  if (springsOf(vehicle, want, nullptr, &s) <= 0) return false;
  static ULONGLONG s_next = 0;
  if (GetTickCount64() >= s_next) {
    s_next = GetTickCount64() + 5000;
    game::log("wheels: replaying; the first was up %.3f of %.3f m, touching %d; we last set %.3f, now %.3f", s.up, s.travel,
              s.touching, s_last, want ? want->up[0][0] : -1.f);
  }
  s_last = want ? want->up[0][0] : -1.f;
  return true;
}

int read(const Entity &vehicle, float spin[kMaxWheels]) {
  for (int i = 0; i < kMaxWheels; ++i) spin[i] = 0.f;
  return eachOf(vehicle, nullptr, spin);
}
float radius(const Entity &vehicle) {
  if (!vehicle.valid() || !ready()) return 0.f;
  const uint64_t handle[2] = {vehicle.a, vehicle.b};
  return sizeOf(handle, kWheelRadius);
}
float width(const Entity &vehicle) {
  float w = 0.f;
  if (vehicle.valid() && ready()) {
    const uint64_t handle[2] = {vehicle.a, vehicle.b};
    w = sizeOf(handle, kWheelWidth);
  }
  return w > 0.05f && w < 0.8f ? w : 0.25f;
}
bool setEach(const Entity &vehicle, const float angle[kMaxWheels], const float spin[kMaxWheels]) {
  float s[kMaxWheels];
  for (int i = 0; i < kMaxWheels; ++i) s[i] = spin[i];
  return eachOf(vehicle, angle, s) > 0;
}

bool set(const Entity &vehicle, float travel, float speed) {
  if (!vehicle.valid() || !ready()) return false;
  const uint64_t handle[2] = {vehicle.a, vehicle.b};
  Seen s;
  int r = apply(handle, travel, speed, &s);
  if (r < 0) {
    g_off = true;
    game::log("wheels: reading a car's wheels faulted; turned off for this run");
    return false;
  }
  // The first moving car now and then: what the game had before each write.
  static ULONGLONG s_next = 0;
  if (fabsf(speed) > 1.f && GetTickCount64() >= s_next) {
    s_next = GetTickCount64() + 5000;
    game::log("wheels: set %d of %d, radius %.2f, travel %.1f m, speed %.1f m/s (was angle %.2f, spin %.1f)", s.set, s.count,
              s.radius, travel, speed, s.angle, s.spin);
  }
  return r > 0;
}

} // namespace ve::wheels
