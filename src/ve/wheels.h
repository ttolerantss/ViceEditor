// ViceEditor - turning a replayed car's wheels.
//
// Replayed cars are placed, not driven, so the game's own wheel physics never
// turns their wheels, and no native sets a wheel's angle. This writes it.
// Read from the 1.0.2.1 executable (offline, 12-21):
//   vehicle + 0x9C            component id
//   0x0515D910(id)            wheels component: count +0x94, wheel pointers +0x98
//   wheel + 0x1290            radius (m)
//   wheel + 0x1280            angle (rad, kept in -pi..pi; the wheel's pose reads it)
//   wheel + 0x1188 -> +0x14   spin speed (rad/s, forward positive)
// The game's update is angle -= speed * dt, so driving forward lowers it.
#pragma once
#include "types.h"

namespace ve::wheels {

// Script thread. travel: metres rolled forward since the clip began; speed:
// forward m/s now (0 while paused). The same travel always gives the same
// angle, so scrubbing and playing backwards work. False if the car has no
// wheels we can reach or this isn't the game build the offsets are from.
bool set(const Entity &vehicle, float travel, float speed);

// Each wheel on its own (wheelspin, locked brakes), for clips that recorded it.
constexpr int kMaxWheels = 6;
int read(const Entity &vehicle, float spin[kMaxWheels]); // rad/s; how many wheels, 0 = none we can reach
float width(const Entity &vehicle);  // the first tire's, in meters; an ordinary one's if it can't be read
float radius(const Entity &vehicle); // metres, the first wheel's; 0 = none we can reach
bool setEach(const Entity &vehicle, const float angle[kMaxWheels], const float spin[kMaxWheels]);

// How far each wheel is pushed up into its arch: wheel + 0x80 (metres, 0 = hanging,
// at most the travel at +0x1180 -> +0x30) and + 0x84 (what is left of it under
// load). Stand-ins don't touch the road, so theirs would hang down into it.
struct Springs { float up[kMaxWheels][2] = {}; };
bool readSprings(const Entity &vehicle, Springs &out);
bool setSprings(const Entity &vehicle, const Springs *want); // null: only looks (for the log)
inline uint32_t packSpring(const float up[2]) {
  auto u = [](float v) { return uint32_t((v > 0.f ? (v < 2.f ? v : 2.f) : 0.f) * 32767.f + 0.5f); };
  return u(up[0]) | (u(up[1]) << 16);
}
inline void unpackSpring(uint32_t bits, float up[2]) {
  up[0] = float(bits & 0xFFFF) / 32767.f;
  up[1] = float(bits >> 16) / 32767.f;
}

} // namespace ve::wheels
