// ViceEditor - what a clip knows about its car radio, and the files beside it.
//
// The game's sound comes as one mix, so a radio heard while recording can't be
// taken out again. It is therefore silent then, and <clip>.radio notes what
// would have played. The editor has the game play a station and keeps that as
// <clip>_radio_recorded.wav or <clip>_radio_<station>.wav, laid out on clip time.
#pragma once
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace ve::radio {

struct Moment {
  float from = 0;       // clip time it came on
  uint32_t station = 0; // 0 = no radio
  uint32_t song = 0;    // the song's title, as the game's text id
  double at = -1;       // seconds into what the station was playing, -1 = not known
  double length = 0;    // and how long that lasts: tells one track from another
};

inline std::string stem(const std::string &clip) {
  const size_t dot = clip.find_last_of('.'), slash = clip.find_last_of("\\/");
  return dot == std::string::npos || (slash != std::string::npos && dot < slash) ? clip : clip.substr(0, dot);
}
inline std::string noteFor(const std::string &clip) { return stem(clip) + ".radio"; }
// choice: -1 as recorded, else a station.
inline std::string soundFor(const std::string &clip, int64_t choice) {
  char end[32];
  if (choice < 0) snprintf(end, sizeof(end), "_radio_recorded.wav");
  else snprintf(end, sizeof(end), "_radio_%08X.wav", unsigned(uint32_t(choice)));
  return stem(clip) + end;
}

inline bool write(const std::string &clip, const Moment &m) {
  FILE *f = nullptr;
  if (fopen_s(&f, noteFor(clip).c_str(), "wb") != 0 || !f) return false;
  fprintf(f, "viceeditor-radio 1\nstation %u\nsong %u\nfrom %.3f\nat %.3f\nlength %.3f\n", m.station, m.song, m.from, m.at, m.length);
  const bool ok = ferror(f) == 0;
  return fclose(f) == 0 && ok;
}
inline Moment read(const std::string &clip) {
  Moment m;
  FILE *f = nullptr;
  if (fopen_s(&f, noteFor(clip).c_str(), "rb") != 0 || !f) return m;
  int version = 0;
  if (fscanf_s(f, "viceeditor-radio %d station %u song %u from %f at %lf length %lf", &version, &m.station, &m.song, &m.from, &m.at,
               &m.length) != 6 || version != 1 || !(m.from >= 0.f) || !(m.length >= 0.0))
    m = Moment();
  fclose(f);
  return m;
}

// Every file of the clip's radio that is there.
inline std::vector<std::string> files(const std::string &clip) {
  std::vector<std::string> out;
  if (GetFileAttributesA(noteFor(clip).c_str()) != INVALID_FILE_ATTRIBUTES) out.push_back(noteFor(clip));
  const size_t slash = clip.find_last_of("\\/");
  const std::string dir = slash == std::string::npos ? "" : clip.substr(0, slash + 1);
  WIN32_FIND_DATAA fd;
  HANDLE h = FindFirstFileA((stem(clip) + "_radio_*.wav").c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) return out;
  do out.push_back(dir + fd.cFileName);
  while (FindNextFileA(h, &fd));
  FindClose(h);
  return out;
}
inline void rename(const std::string &from, const std::string &to) {
  for (const std::string &f : files(from)) MoveFileExA(f.c_str(), (stem(to) + f.substr(stem(from).size())).c_str(), 0);
}

} // namespace ve::radio
