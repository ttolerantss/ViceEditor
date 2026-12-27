// ViceEditor - re-staging a project's clips in the world.
//
// The editor plays a clip back by placing actors on the recorded paths every
// frame ("Exact" playback, as Simple Camera's vehicle clips do it: position,
// rotation and velocity set each tick, collision and gravity off), with each
// ped's recorded skeleton pose applied in the game's FK pass (posehook.h).
//
// Actors: the player character is played by the player's own ped (so the
// outfit matches), and the player's car by their own car when it is the one
// they drove; every other recorded entity gets a spawned stand-in of the same
// model (VISE::_CREATE_VEHICLE / VISE::_CREATE_PED). Stand-in cars get the
// recorded car's mod items (paint, livery, wheels, parts); stand-in peds are
// dressed in the recorded ped's look (outfit collection items, loaded through
// VISE's outfit natives).
//
// Timeline: every recording a project uses is staged once, up front, however
// often the project uses it. One clip is
// active at a time; the others' actors wait hidden, so moving from one clip
// to the next (playback running on, scrubbing across) is instant.
#pragma once
#include "clip.h"
#include "types.h"

#include <vector>

namespace ve::replay {

// Spawn the actors for every clip (blocks while models load: call from the
// script fiber; it waits frames itself). False if nothing could be placed.
// progress(0..1) is called while loading. Clips must outlive the staging.
bool stage(const std::vector<const Clip *> &clips, void (*progress)(float));
void unstage();          // delete stand-ins, give the player (and their car) back
bool staged();
int count();             // staged clips
// Make a clip the active one: at once, unless the game took actors away; those are
// made again, with progress as for stage().
void select(int index, void (*progress)(float) = nullptr);
// Stage more clips after the ones there, which stay as they are. False, with
// nothing changed, when too few stand-ins are left for a fair share: stage them
// all again then. No clip is active afterwards: select one.
bool add(const std::vector<const Clip *> &clips, void (*progress)(float));
int active();
const Clip *clip();      // the active clip

// Place the active clip's actors at clip time t (seconds). Call every tick while shown.
void apply(float t, bool playing);
// Hide the game's own cars and people around the scene (not actors, not the
// player's car or companions); shown again by unstage(). Once a second.
void hideAmbient();

// Entities the camera / lights can follow: one per recorded entity of the active clip.
struct Target {
  uint32_t id;        // ClipEntity::id
  EntityKind kind;
  const char *label;  // "Player", "Vehicle 2", "Ped 5"
};
const std::vector<Target> &targets();
// World position (and heading, degrees) of a recorded entity at time t, from
// the clip itself (so it works even where no actor could be spawned).
bool targetPose(uint32_t id, float t, Vector3 &pos, float &headingDeg);
// The same for a camera to ride with: a person's heading is evened out over about
// a second (a vehicle's while they ride in it), so the camera doesn't whip round
// when they turn on the spot or climb out of a car.
bool followPose(uint32_t id, float t, Vector3 &pos, float &headingDeg);
Entity actorOf(uint32_t id);
// Exporting: recorded shots wait until the frame that will be grabbed.
void holdShots(bool on);

} // namespace ve::replay
