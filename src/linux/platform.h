// ViceEditor on Linux - what the platform files share.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace lnx {

// Numbers are written 1.5 in our files and in ffmpeg's arguments, whatever the
// player's language: the game may have asked for 1,5. For the calling thread.
struct PlainNumbers {
  PlainNumbers();
  ~PlainNumbers();
private:
  void *was_;
};

// ---- Other programs (win32.cpp). Without VISE's LD_PRELOAD. -1: /dev/null.
int spawn(const std::vector<std::string> &args, int in, int out, int err); // pid, or -1
int ended(int pid, bool wait); // 0 still going, 1 it said 0, 2 it failed, 3 it ended but how isn't known
void stop(int pid);            // once nothing of ours is connected to it
bool run(const std::vector<std::string> &args, std::string *said = nullptr); // waits; true: it said 0

bool onPengvin();                    // PengVIn loaded us as a mod of its own (pengvin.h)
std::string titleDir();              // where PengVIn says the game is; empty under other runners
std::string posix(const char *path); // backslashes the other way round (win32.cpp)
void drawToasts();                   // notifications, on top of the UI (stubs.cpp)

// ---- The game's X11 window (x11.cpp), kept up to date by the input thread
struct GameWindow {
  uint32_t id = 0; // 0: none (yet)
  int x = 0, y = 0, w = 0, h = 0; // on the root window
  bool front = false;
};
GameWindow gameWindow();
bool drawsPointer(); // whether the editor draws one: not where the system's own can be seen
void startX11(); // the input thread: keys, mouse, pads and the window's whereabouts
std::string sessionNote(); // why there may be no window, for the log

// ---- Drawing over it (overlay.cpp). bgra: premultiplied, w * h
class Overlay {
public:
  Overlay();
  ~Overlay();
  bool ok() const;
  void show(const GameWindow &over, const uint8_t *bgra, int w, int h);
  void hide();
private:
  struct Impl;
  Impl *p_;
};

} // namespace lnx
