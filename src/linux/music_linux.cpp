// ViceEditor on Linux - music in the editor's menus (ve/music.h): ffmpeg decodes,
// the sound server plays.
#include "platform.h"
#include "pulse.h"
#include "ve/music.h"
#include "ve/paths.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <random>
#include <sys/wait.h>
#include <unistd.h>

namespace game {
void log(const char *fmt, ...);
}

namespace ve::music {
namespace {
constexpr int kRate = 48000;
std::atomic<bool> g_on{false}, g_quit{false}, g_up{false};
std::atomic<float> g_volume{0.4f};
std::string g_track; // the last one, and where it was left; the player's thread only
double g_at = 0;

std::vector<std::string> tracks() {
  std::vector<std::string> out;
  const std::string dir = paths::sub("Music");
  WIN32_FIND_DATAA fd;
  HANDLE h = FindFirstFileA((dir + "\\*").c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) return out;
  do {
    const char *dot = strrchr(fd.cFileName, '.');
    if (!dot || (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
    for (const char *e : {".mka", ".mp3", ".m4a", ".aac", ".flac", ".wav", ".wma", ".ogg", ".opus"})
      if (!strcasecmp(dot, e)) out.push_back(dir + "\\" + fd.cFileName);
  } while (FindNextFileA(h, &fd));
  FindClose(h);
  return out;
}

enum class End { Finished, Stopped, BadFile, NoDevice };

End playTrack(const std::string &path) {
  lnx::Pulse out;
  if (!out.play(kRate, 200)) return End::NoDevice;
  int p[2];
  if (pipe2(p, O_CLOEXEC) != 0) return End::NoDevice;
  const int pid = lnx::spawn({"ffmpeg", "-nostdin", "-v", "error", "-ss", std::to_string(g_at), "-i", lnx::posix(path.c_str()), "-map", "0:a:0", "-f",
                              "s16le", "-ac", "2", "-ar", std::to_string(kRate), "-"}, -1, p[1], -1);
  close(p[1]);
  End end = End::Finished;
  bool any = false;
  float gain = 0;
  const float step = 1.f / (float(kRate) * 1.2f); // full to silent in 1.2 s
  std::vector<int16_t> pcm;
  while (pid > 0) {
    if (g_quit || (!g_on && gain <= 0.f)) { end = End::Stopped; break; }
    const size_t room = out.writable();
    if (room == size_t(-1)) { end = End::NoDevice; break; }
    if (room < 480) { Sleep(10); continue; }
    pcm.resize(room * 2);
    size_t have = 0; // whole frames, whatever pieces the pipe gives
    while (have < room * 4) {
      const ssize_t n = read(p[0], reinterpret_cast<char *>(pcm.data()) + have, room * 4 - have);
      if (n < 0 && errno == EINTR) continue;
      if (n <= 0) break;
      have += size_t(n);
    }
    const size_t frames = have / 4;
    if (!frames) break;
    any = true;
    for (size_t i = 0; i < frames; ++i) {
      gain = g_on ? std::min(1.f, gain + step) : std::max(0.f, gain - step);
      const float k = gain * gain * g_volume;
      pcm[i * 2] = int16_t(float(pcm[i * 2]) * k);
      pcm[i * 2 + 1] = int16_t(float(pcm[i * 2 + 1]) * k);
    }
    out.write(pcm.data(), frames);
    g_at += double(frames) / kRate;
  }
  close(p[0]);
  if (pid > 0) {
    if (end != End::Finished) lnx::stop(pid);
    lnx::ended(pid, true);
  }
  if (!g_quit) Sleep(220); // what is still queued
  return end == End::Finished && !any ? End::BadFile : end;
}

DWORD WINAPI thread(void *) {
  std::vector<std::string> bad;
  static std::mt19937 rng{std::random_device{}()};
  while (g_on && !g_quit) {
    std::vector<std::string> list = tracks();
    list.erase(std::remove_if(list.begin(), list.end(), [&](const std::string &t) { return std::find(bad.begin(), bad.end(), t) != bad.end(); }), list.end());
    if (list.empty()) break;
    const bool resume = g_at > 0 && std::find(list.begin(), list.end(), g_track) != list.end();
    if (!resume) {
      if (list.size() > 1) list.erase(std::remove(list.begin(), list.end(), g_track), list.end()); // not twice in a row
      g_track = list[rng() % list.size()];
      g_at = 0;
    }
    game::log("music: %s%s", g_track.substr(g_track.rfind('\\') + 1).c_str(), resume ? " (from where it was)" : "");
    const End e = playTrack(g_track);
    if (e == End::Stopped) break;
    g_at = 0;
    if (e == End::BadFile) {
      game::log("music: ffmpeg can't play that file, or isn't installed; skipped");
      bad.push_back(g_track);
    }
    if (e == End::NoDevice)
      for (int i = 0; i < 40 && g_on && !g_quit; ++i) Sleep(50);
  }
  for (int i = 0; i < 60 && g_on && !g_quit; ++i) Sleep(50); // nothing to play: don't start again at once
  g_up = false;
  return 0;
}
} // namespace

bool any() {
  static ULONGLONG s_at = 0;
  static bool s_any = false;
  if (GetTickCount64() >= s_at) {
    s_at = GetTickCount64() + 5000;
    s_any = !tracks().empty();
  }
  return s_any;
}
void play(float volume) {
  g_volume = std::max(0.f, std::min(1.f, volume));
  if (!any()) return;
  g_on = true;
  if (!g_up.exchange(true)) CloseHandle(CreateThread(nullptr, 0, thread, nullptr, 0, nullptr));
}
void stop() { g_on = false; }
void shutdown() {
  g_quit = true;
  g_on = false;
  for (int i = 0; i < 50 && g_up; ++i) Sleep(10);
}
} // namespace ve::music
