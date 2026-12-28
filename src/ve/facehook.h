// ViceEditor - reading and writing faces in the game (see facedata.h, facetrack.h).
//
// RecordFaces and PlayFaces in the ini. FaceStep (not listed there) says where a face is written: 1 in the cloth step, 2 in the pose step,
// 3 in both. It is read in the pose step, the later one; without it, in the cloth step.
//
// Each of posehook's slots has a face beside it, so whoever's pose is watched or driven
// has their face watched or driven. The steps run on the game's worker threads.
#pragma once
#include <cstdint>
#include <string>
#include "facedata.h"

namespace ve::face {

bool recording(); // RecordFaces=1
bool playing();   // PlayFaces=1

// The pose step's hook, once; only asked for by who needs it. tap: for tests, sees every
// job before anything is done with it (worker threads).
bool installPoseStep();
void tapPose(void (*tap)(uint8_t *job));

// From posehook.
void bind(int slot, uint64_t state, bool drive);
void unbind(int slot);
void onCloth(uint8_t *job);

// Script thread.
bool latest(int slot, Now &out); // of a watched one; false if nothing new came
void set(int slot, const Now &now); // of a driven one
std::string describe();

} // namespace ve::face
