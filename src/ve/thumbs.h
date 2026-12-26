// ViceEditor - pictures of clips and projects for the menus.
//
// A small JPEG beside each .veclip and .veproj. A clip's is taken half a second
// into the recording; a clip from before this gets one the first time it is open
// in a project. A project's is the shot on screen when the project is left.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace ve::thumbs {

// The .jpg beside a .veclip or .veproj.
inline std::string fileFor(const std::string &path) {
  size_t dot = path.find_last_of('.'), slash = path.find_last_of("\\/");
  if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) return path + ".jpg";
  return path.substr(0, dot) + ".jpg";
}

bool enabled();                        // Pictures=1 in ViceEditor.ini
bool ask(const std::string &path);     // take the next frame for this clip or project
void tick();                           // script thread: saves the frame once it is here
bool busy();                           // asked for, not here yet
void drop();                           // forget the request
// Changes with the picture; 0 when there is none.
uint32_t stamp(const std::string &path);

// The middle 16:9 of an RGBA frame at up to 960 x 540, as BGR (rows w * 3 long).
std::vector<uint8_t> shrink(const uint8_t *rgba, uint32_t w, uint32_t h, uint32_t &outW, uint32_t &outH,
                            bool whole = false); // the 16:9 middle, or the whole picture in its own shape
bool writeJpeg(const std::string &file, const std::vector<uint8_t> &bgr, uint32_t w, uint32_t h);

} // namespace ve::thumbs
