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
float radius(const Entity &vehicle); // metres, the first wheel's; 0 = none we can reach
bool setEach(const Entity &vehicle, const float angle[kMaxWheels], const float spin[kMaxWheels]);

} // namespace ve::wheels
