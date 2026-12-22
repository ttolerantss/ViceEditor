// ViceEditor - exporting a project or a clip to a video file.
//
// A slow, offline render: the replay is stepped one output frame at a time,
// the world runs at a crawl (SET_TIME_SCALE) so ambient motion stays in step,
// each frame is grabbed from the game's swapchain (capture.h, no ReShade) and
// piped to ffmpeg as raw RGBA. Motion blur and supersampling average several
// sub-frames per output frame; upscaling is ffmpeg's lanczos scaler, so a
// 1080p game can export a sharp 1440p or 4K file (slowly).
//
// Formats: MP4 (H.264), MP4 (H.265), MOV (ProRes 422 HQ), WebM (VP9), GIF,
// and PNG sequence. PNG needs nothing extra (Windows' WIC encoder); every
// other format needs ffmpeg.exe, which ViceEditor does not ship: put it in
// <mods>\ViceEditor\ or on PATH, or set FfmpegPath in ViceEditor.ini.
// The destination is picked in a standard Windows Save dialog.
#pragma once
#include "project.h"
#include <string>

namespace ve::exporter {

enum class Format : int { Mp4H264 = 0, Mp4H265, MovProRes, WebM, Gif, PngSequence, Count };
const char *formatName(Format f);
const char *formatExt(Format f);
bool needsFfmpeg(Format f);
bool ffmpegFound();

struct Options {
  Format format = Format::Mp4H264;
  int fps = 30;               // 24, 30, 60
  int quality = 1;            // 0 good, 1 high, 2 near-lossless
  float upscale = 1.0f;       // 1, 1.5, 2 (lanczos)
  int subframes = 1;          // 1 = off; 4/8/16 = motion blur + anti-aliasing
  bool wholeProject = true;   // all clips in order, or only the current one
  int clip = 0;               // when !wholeProject
};

// Ask where to save (Windows Save dialog). Script fiber; waits frames itself.
bool chooseDestination(const Project &p, const Options &o, std::string &path);

// Run the export. Script fiber; blocks (waiting frames) until done or
// cancelled (Esc / B). progress(done, total) is called every frame so the
// caller can draw. Returns false with *error set on failure.
bool run(Project &p, const Options &o, const std::string &path,
         void (*progress)(int done, int total, const char *status), std::string *error);

} // namespace ve::exporter
