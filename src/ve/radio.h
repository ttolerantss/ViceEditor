// ViceEditor - the game's radio: what a car is tuned to, and tuning one ourselves.
// Script thread only. See radiofile.h for how clips use it.
#pragma once
#include "nat.h"
#include "radiofile.h"

#include <string>
#include <vector>

namespace ve::radio {

struct Station { uint32_t id = 0; std::string name; };
const std::vector<Station> &stations();       // those the player has, asked for once a session
std::string nameOf(uint32_t station);
std::string textOf(uint32_t id);              // the game's text for an id, or empty

bool playing(const Entity &who, Moment &out); // false: its radio is off
bool tune(const Entity &who, uint32_t station); // on, at this station
void release(const Entity &who);              // off, and its own station again
uint32_t stationOf(const Entity &who);
float loudness(const Entity &who);
bool skipTo(uint32_t station, const Moment &m); // to that place, if the station still plays the same thing

} // namespace ve::radio
