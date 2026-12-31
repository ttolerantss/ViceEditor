// ViceEditor on Linux - the log file (logfile.h).
#include "logfile.h"
#include "game.h"

#include <windows.h>

#include <atomic>
#include <fcntl.h>
#include <mutex>
#include <unistd.h>

namespace logfile {
namespace {
std::atomic<int> g_file{-1};
std::once_flag g_once;
std::atomic<const char *> g_doing{"starting"};

void put(const char *s, size_t n) {
  const int f = g_file;
  if (f >= 0 && ::write(f, s, n) < 0) {}
}
void open() {
  std::string dir = std::string(game::pluginDir()) + "ViceEditor";
  CreateDirectoryA(dir.c_str(), nullptr);
  dir += "\\ViceEditor";
  // A reload while the game runs carries on in the same file.
  const std::string now = std::to_string(getpid());
  const char *was = getenv("VICEEDITOR_LOG");
  if (!was || now != was) {
    for (int i = 3; i > 0; --i)
      MoveFileExA((i > 1 ? dir + "." + std::to_string(i - 1) + ".log" : dir + ".log").c_str(), (dir + "." + std::to_string(i) + ".log").c_str(),
                  MOVEFILE_REPLACE_EXISTING);
    setenv("VICEEDITOR_LOG", now.c_str(), 1);
  }
  g_file = ::open(lnx::posix((dir + ".log").c_str()).c_str(), O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0644);
}
} // namespace

std::string viseRelease() { // from the bundle's manifest, beside the plugins folder
  FILE *f = fopen((std::string(game::pluginDir()) + "..\\manifest.json").c_str(), "rb");
  if (!f) return "unknown";
  char buf[4096], v[32] = "";
  buf[fread(buf, 1, sizeof(buf) - 1, f)] = 0;
  fclose(f);
  const char *p = strstr(buf, "\"version\"");
  return p && sscanf(p, "\"version\" : \"%31[0-9A-Za-z.+-]\"", v) == 1 ? v : "unknown";
}

std::string withoutUser(const std::string &s) { // /home/<user>/...
  std::string out;
  for (size_t i = 0; i < s.size();) {
    const char *p = s.c_str() + i;
    if ((p[0] == '\\' || p[0] == '/') && strncmp(p + 1, "home", 4) == 0 && (p[5] == '\\' || p[5] == '/') && p[6]) {
      out.append(p, 6);
      out += "<user>";
      i += 6;
      while (i < s.size() && !strchr("\\/\"", s[i])) ++i;
    } else out += s[i++];
  }
  return out;
}

void write(const char *msg) {
  std::call_once(g_once, open);
  SYSTEMTIME t;
  GetLocalTime(&t);
  char at[24];
  snprintf(at, sizeof(at), "[%02d:%02d:%02d.%03d] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
  const std::string s = at + withoutUser(msg) + "\n";
  put(s.c_str(), s.size()); // one write, so lines from two threads can't mix
}

void start(const char *version, unsigned hook, unsigned gameBuild) {
  std::call_once(g_once, open);
  SYSTEMTIME t;
  GetLocalTime(&t);
  char b[512];
  const int n = snprintf(b, sizeof(b),
                         "Vice Editor %s for Linux, %04d-%02d-%02d %02d:%02d\nVISE %s (plugin interface %06X), game build %u%s\n"
                         "Reporting a problem? Send this file. User names are left out; clip and project names are not.\n\n",
                         version, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, viseRelease().c_str(), hook, gameBuild,
                         gameBuild == 1794606036u ? " (1.0.2.1)" : gameBuild ? " (NOT 1.0.2.1)" : " (not recognised)");
  if (n > 0) put(b, size_t(n));
}

// Crashes are the runner's and VISE's to report; what we were busy with is not known there.
void watch() {}
void unwatch() {}
void doing(const char *what) {
  if (g_doing.exchange(what) != what) write(what);
}
} // namespace logfile
