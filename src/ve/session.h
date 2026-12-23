// ViceEditor - one clip of a project, staged and shown.
//
// Shared by the editor and the exporter: loads the clip file, stages the
// replay, owns the script camera, and each frame places actors, camera,
// effects and lights for clip time t. While a session is open it also keeps
// the scene clean ("de-render"): no ambient peds or traffic (density 0 every
// frame, the area cleared once), the game's HUD and minimap hidden, the clock
// and weather as recorded (or as the project sets them).
#pragma once
#include "camtrack.h"
#include "clip.h"
#include "project.h"

namespace ve::session {

// Open clip `index` of the project. The first call stages every clip of the
// project (progress(0..1) while it does); after that, opening another clip of
// the same project is instant, so playback runs on from one clip to the next.
// A recording the project uses more than once is staged once, and one added
// since is staged by itself, beside those already there.
// False if the clip file can't be read or nothing could be staged.
bool open(Project &p, int index, void (*progress)(float));
void close();                 // unstage, camera back to the game, effects cleared
bool isOpen();
int index();
ProjectClip *pclip();
const Clip *clip();
float start();                // trimmed in point (s)
float end();                  // trimmed out point (s)
float first();                // the first recorded moment, whatever the trim (the last is clip()->duration())
// Any staged clip of the project (null if it couldn't be read), and its trims.
const Clip *clipAt(int index);
float startOf(int index);
float endOf(int index);

// Show clip time t. With keyframes the camera follows them; otherwise
// (freeCam) the user flies it. Returns the camera pose used.
camtrack::Pose show(float t, bool playing, bool freeCam);
// The camera mode and target to use while the clip has no keyframes, so
// Follow / Look At / Chase work straight away (before, they only took effect
// in a keyframe, and a clip with none kept the camera where it was).
void setLive(CamMode mode, int target);
// The same from a camera saved earlier: it takes its place on the target as it
// is at clip time t, wherever the target stands right now.
void setLiveKey(const Keyframe &view, float t);

// The live camera (for adding keyframes from where the user flew).
void cameraState(Vector3 &pos, float &pitch, float &yaw);
void setCamera(const camtrack::Pose &p); // move the free camera there
int camHandle();

// Exporting: the camera takes no input. A clip with no keyframes keeps the
// camera it was given (or rides with the live mode's target) and its own look.
void setHold(bool on);
// Behind the player at clip time t: where a clip with no keyframes starts.
bool defaultCamera(float t, camtrack::Pose &out);
bool ridingAt(uint32_t id, float t); // recorded inside a vehicle at that moment

// Whether keys, mouse and sticks move the free camera (the Edit Camera switch).
void setInput(bool on);
void refreshWorld();          // clock and weather again, after the clip's settings changed

// Per-frame scene hygiene, also used while the editor menus show without a clip.
void keepClean();
void restoreWorld();          // HUD and densities back (on editor exit)

// Leave the player's character out of every shown frame (editor and export).
void setHidePlayer(bool hide);

// The game's own camera as recorded: the clip's view until the user flies or keys it.
bool gameCamera();
bool recordedCamera(float t, camtrack::Pose &out); // where it was at clip time t
bool hasGameCamera();
void setGameCamera(bool on);

} // namespace ve::session
