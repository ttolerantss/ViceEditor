// ViceEditor - projects: clips on a timeline, camera keyframes, effects, lights.
//
// A project (<mods>\ViceEditor\Projects\<name>.veproj, plain text) holds an
// ordered list of clips. Each clip has its own trim (in/out), playback speed,
// camera keyframes and lights. Every keyframe carries the whole Photo Studio
// camera and effects state (focal length, focus, aperture, shutter, exposure,
// grain, ... see Settings), so the look can change over a shot and blends
// between keys along with the camera.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace ve {

// How the camera gets from one keyframe to the next.
enum class Transition : uint8_t {
  Cut = 0,     // hold this key, jump at the next
  Linear,      // constant speed
  Smooth,      // ease in and out
  EaseIn,      // start slow
  EaseOut,     // end slow
  Spline,      // smooth path through the neighbouring keys (Catmull-Rom), smooth timing
  Count
};
const char *transitionName(Transition t);

// What the camera is tied to at a keyframe.
enum class CamMode : uint8_t {
  Free = 0,    // world position and rotation as keyed
  LookAt,      // keyed position, always aimed at the target
  Follow,      // keyed offset in the target's frame (turns with it), aimed as keyed
  Chase,       // behind the target at the keyed distance/height, smoothed, aimed at it
  Mounted,     // bolted to the target (offset and rotation in its frame, no smoothing)
  Count
};
const char *camModeName(CamMode m);

// Photo Studio's camera and effects (docs/camera-replay/photo-mode.md). Ranges
// follow the PhotoMode_*Min/Max timecycle pairs; 0 is the slider's middle for
// signed values. Defaults leave the game's look alone.
struct Settings {
  // Camera
  float fov = 50.0f;             // Field of View (deg)
  float roll = 0.0f;             // Roll (deg)
  bool dof = false;              // Depth of Field
  float focusDistance = 10.0f;   // Focus Distance (m)
  float aperture = 0.5f;         // Aperture 0 (wide, shallow) .. 1 (narrow, deep)
  float shutter = 0.0f;          // Shutter speed as motion blur 0..1
  float shake = 0.0f;            // handheld shake 0..1
  int aspect = 0;                // Aspect Ratio: an id of framing::kFrames; 0 = Full Screen, no bars
  bool grid = false;             // Grid (editor only)
  // Effects
  int filter = 0;                // 0 None, 1..N filters (effects.h)
  float filterIntensity = 1.0f;
  float exposure = 0.0f;         // -1..1 -> gain 0..2
  float contrast = 0.0f;         // -1..1 (shadows dark / highlights bright together)
  float saturation = 0.0f;       // -1..1 -> 0..2
  float gamma = 0.0f;            // -1..1 -> 0.5..2
  float shadows = 0.0f;          // -1..1
  float highlights = 0.0f;       // -1..1
  float temperature = 0.0f;      // -1..1 -> 2500..8000 K (0 = game's)
  float tint = 0.0f;             // -1..1
  float vignette = 0.0f;         // 0..1
  float grain = 0.0f;            // 0..1
  float bloom = 0.0f;            // 0..1
  float lensFlare = 0.0f;        // 0..1
  float chromatic = 0.0f;        // 0..1
  bool mirror = false;
};
// Blend two settings (numbers lerp, switches and lists take a's until k = 1).
Settings lerpSettings(const Settings &a, const Settings &b, float k);
// The slope a value passes a keyframe with: d0 and d1 are its speeds over the h0
// and h1 seconds before and after. It turns back or holds there: none.
float passSlope(float d0, float h0, float d1, float h1);
float hermite(float a, float b, float slopeA, float slopeB, float h, float u); // from a to b over h seconds, at u 0..1
// Settings between b and c, `h[1]` seconds apart, at u 0..1, coming from a and
// going on to d without stopping. a or d null: from or to a standstill.
Settings glideSettings(const Settings *a, const Settings &b, const Settings &c, const Settings *d, const float h[3], float u);
// `look` on the camera of `to`: all but its field of view, roll, focus distance and grid.
void applyLook(Settings &to, const Settings &look);

struct Keyframe {
  float t = 0;                   // clip time (s)
  float pos[3] = {0, 0, 0};      // world (Free/LookAt) or target-local offset (Follow/Mounted); Chase: x=distance z=height
  float rot[3] = {0, 0, 0};      // pitch, roll (Mounted: the target-local roll less Settings::roll), yaw (deg); local to the target for Mounted/Follow
  CamMode mode = CamMode::Free;
  int target = -1;               // ClipEntity id, or -1 (player)
  Transition transition = Transition::Smooth;
  Settings s;
};

// A light (photo mode's placeable lights, plus tracking).
enum class LightMode : uint8_t { World = 0, Attached, Camera, Count };
const char *lightModeName(LightMode m);
struct Light {
  // Which of the preset's values this light has its own of, one bit each.
  unsigned overrides() const {
    const bool own[] = {type >= 0, inner >= 0, outer >= 0, areaW >= 0, areaH >= 0, rectH >= 0, rectV >= 0, customColour, softness >= 0, shadowMode >= 0};
    unsigned bits = 0;
    for (unsigned i = 0; i < sizeof(own); ++i) bits |= unsigned(own[i]) << i;
    return bits;
  }
  bool on = true;
  LightMode mode = LightMode::Attached;
  int target = -1;               // ClipEntity id (Attached), -1 = player
  float pos[3] = {0, 1.5f, 1.0f}; // world (World), target-local (Attached), camera-local (Camera)
  uint8_t rgb[3] = {255, 236, 214};
  float intensity = 4.0f;        // point-light fallback (ini GameLights=0)
  float range = 8.0f;            // point-light fallback
  // Photo Studio lights (the game's managed lights, camtrack::drawLights):
  int preset = 0;                // the game's light preset (type, shape, look)
  bool customColour = false;     // false: the preset's own colour
  float power = 1.0f;            // x the preset's brightness (0..2)
  float softness = 2.5f;         // falloff in metres 0..50 (new lights 2.5); < 0 = the preset's
  bool shadows = true;           // old projects only (now shadowMode)
  // Photo Studio's Lighting rows (docs/camera-replay/photo-studio-lights.md section 5).
  // A negative value keeps what the preset gives the light.
  int level = 50;                // Intensity slider 0..100 (the game's default 50)
  float rotation = 90.f;         // Rotation slider 0..180; roll = rotation - 90 degrees
  int type = -1;                 // 0 point, 1 spot, 2 area, 3 rect
  int shadowMode = -1;           // 0 off, 1 moving, 2 static
  float inner = -1, outer = -1;  // spot cone (degrees)
  float areaW = -1, areaH = -1;  // area / rect size (metres)
  float rectH = -1, rectV = -1;  // rect barn-door angles (degrees)
  float hsv[3] = {30.f, 16.f, 100.f}; // Colour rows when customColour (hue deg, sat and brightness 0..100)
  bool aimAtTarget = true;       // point at the target; else along aim[]
  float aim[2] = {-20.f, 0.f};   // pitch, yaw (deg) when not aiming at the target
  bool aimRides = false;         // that yaw is from the target's or the camera's heading, so it turns along
};

uint32_t newClipId();            // never the same twice while the game runs

struct SpeedPoint { float t = 0, speed = 1; }; // clip time (s), playback speed there

struct ProjectClip {
  uint32_t id = newClipId();     // tells copies of one recording apart; not saved, kept by undo
  std::string path;              // .veclip
  std::string name;
  float in = 0, out = -1;        // trim (s); out < 0 = to the end
  float speed = 1.0f;            // playback speed (slow motion < 1)
  std::vector<SpeedPoint> ramp;  // sorted by t; any: the speed eases from one to the next (film.h)
  float fadeIn = 0, fadeOut = 0; // from and to black, in seconds of film
  float cross = 0;               // crossfade into the next clip, in seconds of film; takes the place of its fades there
  std::vector<Keyframe> keys;    // sorted by t
  std::vector<Light> lights;
  Settings look;                 // filter, focus and the rest while there are no keyframes (keyframes have their own)
  bool hideAmbient = true;       // keep traffic and passers-by away ("de-render")
  int64_t weather = -1;          // weather hash; -1 = as recorded (64-bit: half of all hashes are negative as an int)
  int hour = -1, minute = 0;     // -1 = as recorded
  float volume = 1.0f;           // the clip's own sound, 0..1
  int64_t radio = -1;            // -1 as recorded, 0 off, else the station (radiofile.h)
  float radioVolume = 0.7f;      // 0..1
  // Where the camera was left while the clip has no keyframes: each clip opens
  // with its own view again, and exports with it.
  bool hasView = false;
  bool viewGame = false;         // the camera as recorded
  Keyframe view;                 // mode, target, place (in that mode's space), FOV and roll
};

struct Project {
  std::string name;
  std::string path;
  std::vector<ProjectClip> clips;
  int64_t modified = 0;

  bool save();                   // to path (Projects\<name>.veproj)
};

bool loadProject(const std::string &path, Project &out);
std::vector<Project> listProjects(); // names and paths only, newest first
std::string projectPath(const std::string &name);
bool deleteProject(const std::string &path); // to the Recycle Bin

// Keyframe helpers.
void sortKeys(ProjectClip &c);
int keyAt(const ProjectClip &c, float t, float tolerance = 0.05f); // index or -1

} // namespace ve
