// ViceEditor - what lies under a tire, and what the game has it throw up.
#pragma once
#include "dust.h"
#include "types.h"

namespace ve::ground {

// Script thread. at: near the tire's middle. False: nothing there, or this
// isn't the game build the addresses are from. material: 0 = none found.
bool under(const Entity &vehicle, const Vector3 &at, dust::Rule &out, uint32_t &material);
bool wet(); // the roads, as the game counts it for its own wheels

} // namespace ve::ground
