// ViceEditor - the game's sound, recorded with each clip.
//
// While a clip records, what this process plays (engine, radio, voices, city)
// is captured with Windows' process loopback (WASAPI, Windows 10 2004 or later;
// no other program's sound, no microphone) and saved beside the clip as
// <clip>.wav: 48 kHz, 16-bit, stereo, laid out on the clip's own time. The
// editor plays it along with the picture, and exports carry it.
//
// It is the sound as heard where the player was: it doesn't move with the
// editor's camera. Slow motion lowers its pitch.
#pragma once
#include "film.h"

#include <memory>
#include <string>
#include <vector>

struct _GUID;

namespace ve::sound {

std::string fileFor(const std::string &clipPath); // the .wav beside a .veclip
bool has(const std::string &clipPath);            // recorded with sound (looked up at most once a second)

// Recording. mark() ties clip time to the clock, every tick.
void startRecording();
void mark(float clipTime);
void stopRecording(const std::string &clipPath, float duration); // written in the background
void dropRecording();                                            // the clip wasn't kept

// Playback: call play() every frame while the clip plays, at its clip time.
// It also fades out by itself when the calls stop coming (loading, closed).
void play(const std::string &clipPath, float t, float speed, float volume);
void stop();    // paused: fades out at once
void release(); // forget the loaded sounds (the project was closed)

// One stretch of a clip in an export.
struct Segment {
  std::string clipPath;
  float from = 0, speed = 1, volume = 1;
  double seconds = 0; // of output
  std::shared_ptr<const film::Warp> warp; // with a speed ramp: instead of from and speed
  double overlap = 0;                     // starts this long before the last one ends (a crossfade)
  float fadeIn = 0, fadeOut = 0;          // seconds of output
};
// The segments one after the other as one .wav. False when none has sound (or on a write error).
bool mix(const std::vector<Segment> &segments, const std::string &wavPath);

// The editor is open: silence the rest of the game (live radio, passers-by,
// engines), so only the clip's own sound is heard. Off again when it closes; if
// the game went down meanwhile, the next start puts it right.
void muteGame(bool on);
void recoverMute();
const _GUID &session(); // the sound session muteGame spares

void shutdown();

} // namespace ve::sound
