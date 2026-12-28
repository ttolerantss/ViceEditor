// ViceEditor - full-skeleton pose capture and playback.
//
// GTA VI evaluates every ped's skeleton in one function (the "unified skeletal
// pass", RVA 0x04DA5740 in 1.0.2.1): rcx = the ped's pose state, rdx = the
// frame of animated channel floats, r8 = 12-byte channel records, one per bone
// (u16 translation / rotation / scale float index, bit 15 = shared stand-in).
// Reading the channels at the pass entry gives the ped's local pose for this
// frame (capture); writing them there sets it (playback). Writing local bones
// any other time is erased by the pass.
//
// Ported from VISE's anim-pose bridge (core/src/core_dll.cpp, core/include/
// vise/anim_pose.hpp, MIT, (c) letilav0) and its notes in docs/re-deep/
// skeleton-pose-1.0.2.1.md. The detour reads and writes only inside the span
// the records and the state's bone count allow, under SEH; a fault disables it.
//
// Threads: the pass runs on the game's worker threads. The script thread names
// which pose states to watch (capture) or drive (playback); the detour copies
// under a per-slot sequence lock. No lock is taken in the detour.
#pragma once
#include <cstdint>
#include <string>
#include "arms.h"
#include "clip.h"
#include "types.h"

namespace ve::pose {

// Install the hook (script thread, once). False: no capture or playback of
// poses (ghosts still move; the log says why). Safe to call again.
bool install();
bool active();

// Script thread: a ped's pose state (what the pass gets in rcx), or 0.
uint64_t stateOf(const Entity &ped);

// Script thread: the arms of the skeleton with this state, bones counted from the
// start of its group; key is that group's (PoseGroup::key). known = false: not found.
arms::Skeleton armsOf(uint64_t state, uint32_t *key);

// Capture: watch a state; latest() copies its newest pose (false if none yet).
// A busy street has 50 people in the recorder's sight; with 32 the rest had no movement.
constexpr int kSlots = 128;
int watch(uint64_t state);          // slot, or -1 when full
void unwatch(int slot);
bool latest(int slot, PoseFrame &out, uint64_t *frameNo = nullptr);

// Playback: drive a state with a pose until cleared.
int drive(uint64_t state);          // slot, or -1 when full
void setPose(int slot, const PoseFrame &pose);
void undrive(int slot);
void clearAll();

// For tests: sees every cloth job (worker threads) before anything is done with it; null: none.
void tapCloth(void (*tap)(uint8_t *job));

// Diagnostics for the log: pass calls, matched states, faults.
std::string describe();
uint64_t seen(int slot); // pass calls that matched this slot's state
// Bone groups on a ped now: body, face and one per garment. 1 or 2 = nothing on (or far away).
int meshGroups(const Entity &ped);

} // namespace ve::pose
