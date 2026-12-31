// ViceEditor - the camera and lights of a clip at a given time.
//
// Keyframes are resolved against the recorded scene at time t: a Follow or
// Mounted key's position is an offset in its target's frame at t, so the
// camera rides along; LookAt and Chase aim at the target at t. Then the pair
// of keys around t is blended with the first key's transition (cut, linear,
// smooth, ease in, ease out, spline through the neighbours). Targets come from
// the clip itself (replay::targetPose), so any recorded entity can be tracked,
// and a later multiplayer clip's other players are just more targets.
//
// The script camera has no collision and no range limit; streaming follows the
// camera (SET_FOCUS_POS_AND_VEL) so far-away shots load.
#pragma once
#include "project.h"
#include "types.h"

#include <vector>

struct Flight; // camera.h

namespace ve::camtrack {

struct Pose {
  Vector3 pos{};
  float pitch = 0, yaw = 0;     // degrees
  Settings s;                   // fov, roll, focus, effects...
};

// The camera at clip time t. False when the clip has no keyframes.
bool evaluate(const ProjectClip &c, float t, Pose &out);

// A keyframe from the current camera, in the given mode and target, at time t:
// the position/rotation are converted into that mode's space.
Keyframe capture(const Vector3 &camPos, float pitch, float yaw, const Settings &s, CamMode mode, int target, float t);

// A keyframe changed to another mode, showing `view` (where it is, from resolveKey) at time t as before.
Keyframe inMode(const Keyframe &k, const Pose &view, CamMode mode, float t);

// One keyframe resolved at time t (a Follow key rides with its target).
bool resolveKey(const Keyframe &k, float t, Pose &out);

// Place the clip's lights for this frame: the game's own Photo Studio lights
// (managed lights, with presets and shadows), or point lights with ini
// GameLights=0.
void drawLights(const ProjectClip &c, float t, const Pose &cam);
// Where each light is and points, for the editor's own markers (drawLights fills it).
struct LightMark {
  int index;
  Vector3 pos, dir;
  bool on;
};
const std::vector<LightMark> &lightMarks();
// Puts a new light where Photo Studio's Add Light would, for its target.
void placeLight(Light &l, float t, const Pose &cam);
// Puts a light at a place in the world, whatever it moves with.
void moveLight(Light &l, const Vector3 &to, float t, const Pose &cam);
// Points a light by hand, off its target. The direction turns with whatever the light moves with.
void pointLight(Light &l, float pitch, float yaw, float t, const Pose &cam);
// Flies a light as the camera is flown, from where it is now. False when nothing was asked for.
bool flyLight(Light &l, const LightMark &at, const Flight &f, float t, const Pose &cam);
// Another mode, with the light staying where it is and pointing the same way.
void setLightMode(Light &l, LightMode mode, const LightMark &at, float t, const Pose &cam);
// The lamp Photo Studio shows in the world where a light is, for one light of the clip
// (-1 none). Drawn by the game, so off for pictures and exports. It takes effect in drawLights.
void showLamp(int index);
bool lampShown(int index);
// Remove the game lights (closing the project).
void clearLights();
// Number of the game's light presets (0 with GameLights=0 or while they load, -1 when they can't be used).
int lightPresets();
// The game light standing in for clip light i (-1 when there is none yet), so
// the Lighting rows can show what the preset gave it.
int gameLight(size_t i);

// What each of the game's six Photo Studio presets is (photomodelightpresets),
// for names and for showing preset values before the light exists.
struct PresetInfo {
  uint32_t title;
  const char *name;
  int type;
  float inner, outer, areaW, areaH, falloff;
};
const PresetInfo *presetInfo(int preset); // null past the six

// Focus distance to the target (for "auto focus on target").
float distanceTo(int target, float t, const Vector3 &from);

} // namespace ve::camtrack
