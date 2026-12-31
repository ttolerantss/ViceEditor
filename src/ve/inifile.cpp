// ViceEditor - writes ViceEditor.ini (see inifile.h).
#include "inifile.h"
#include "binds.h"
#include "game.h"
#include "paths.h"

#include <windows.h>

#include <cstdio>
#include <cstring>
#include <vector>

namespace ve::inifile {
namespace {

// Settings for people. The ones for finding faults (README) are left out: a
// value written here would outlive a better default in a later version.
struct Item { const char *key, *def, *note; }; // no key: a heading
const Item kSettings[] = {
    {nullptr, nullptr, "RECORDING"},
    {"RecordPadHoldMs", "600", "How long the controller buttons are held before recording starts, in milliseconds"},
    {"RecordRate", "30", "Samples per second, 5 to 60"},
    {"RecordRadius", "60", "How far away people are recorded, in metres"},
    {"RecordPeds", "24", "Most people recorded"},
    {"RecordAnimals", "16", "Most animals recorded, counted apart from people"},
    {"RecordVehicleRadius", "150", "How far away vehicles are recorded, in metres"},
    {"RecordVehicles", "40", "Most vehicles recorded"},
    {"RecordSound", "1", "Record the game's sound with the clip (1 on, 0 off). Never your microphone or other programs"},
    {"RecordExplosions", "1", "Keep explosions with the clip. They don't play back yet (1 on, 0 off)"},
    {"RadioPerClip", "1", "Your radio is silent while a clip records, and each clip in a project gets its own (1). 0 records it with the game's sound, for good"},
    {"Pictures", "1", "Take a picture of each clip and project for the menus (1 on, 0 off)"},
    {nullptr, nullptr, "EDITOR"},
    {"EditorCameraSpeed", "0.15", "Camera speed. The editor saves it here when it closes"},
    {"MenuMusic", "1", "Music in the menus, from ViceEditor\\Music (1 on, 0 off)"},
    {"MenuMusicVolume", "40", "Its volume, 0 to 100"},
    {"CheckForUpdates", "1", "Ask GitHub once per game session if a newer ViceEditor is out, and say so in the main menu (1 on, 0 off)"},
    {"MuteGameInEditor", "1", "Silence the live game while the editor is open (1 on, 0 off)"},
    {"ReplayShots", "1", "Fire recorded shots again on playback (1 on, 0 off)"},
    {"ShotsHitPeople", "1", "People can be hit by those shots (1 on, 0 off)"},
    {"FillBones", "1", "Fill in clothes and faces of people the game animated in little detail (1 on, 0 off)"},
    {"DetailScale", "2", "How much farther people and cars keep their detail while paused and in exports (1 = as in the game, up to 4)"},
    {"RideWithTarget", "1", "While a clip plays, let the game carry a mounted or following camera along with its target (1 on, 0 off; not used on Linux)"},
    {"EditorLights", "1", "The Lighting tab, with Photo Studio's own lights. Set to 0 if the game crashes when a light is added (1 on, 0 off)"},
    {"StagingSeconds", "60", "Longest time spent placing passers-by and traffic for each clip when a project opens"},
    {"TyreSmoke", "1", "Smoke from wheels that spin faster than the car rolls (1 on, 0 off)"},
    {"WheelDust", "1", "Dust, dirt, sand, grass and spray thrown up by the tires, by the ground they are on (1 on, 0 off)"},
    {"TyreMarkWidth", "24", "Tyre marks from sliding wheels: their width in cm (0 = none)"},
    {"BoneSizes", "1", "Play back the recorded sizes of muscles and clothes (1 on, 0 off)"},
    {"RecordFaces", "1", "Record how faces move (1 on, 0 off)"},
    {"PlayFaces", "1", "Play back recorded faces (1 on, 0 off)"},
    {"FirstPersonArms", "1", "Put the arms back to the shoulders in clips recorded in first person (1 on, 0 as recorded)"},
    {"StandInPeds", "24", "Most people shown per clip. Lower it if playback is slow"},
    {"StandInAnimals", "12", "Most animals shown per clip, counted apart from people"},
    {"StandInVehicles", "32", "Most vehicles shown per clip"},
    {"StandInTotal", "160", "Most people, animals and vehicles for a whole project"},
    {nullptr, nullptr, "EXPORT"},
    {"ExportFormat", "0", "0 MP4 H.264, 1 MP4 H.265, 2 MOV ProRes, 3 WebM, 4 GIF, 5 PNG sequence"},
    {"LastExportFolder", "", "Where the last export was saved"},
    {"FfmpegPath", "", "Full path of ffmpeg.exe. Blank: looks in the ViceEditor folder, then on PATH"},
    {"ExportSettleFrames", "2", "Frames the game gets to settle before each exported frame. Higher is slower and cleaner"},
    {nullptr, nullptr, "GAME"},
    {"Language", "auto", "The language of the menus: auto (as Windows), en-US, or the name of a file in ViceEditor\\Locales, such as de-DE"},
    {"GameFolder", "", "The folder data.rpf is in, for the game's fonts. Blank: found by itself"},
    {"UiBackend", "0", "0 draws the interface in its own window over the game, 1 with VISE's overlay"},
};

const char kTop[] =
    "; Vice Editor settings\r\n"
    ";\r\n"
    "; Close the game before changing anything: the file is read when the game starts.\r\n"
    "; Delete a line, or the whole file, to get the defaults back.\r\n"
    "\r\n"
    "[ViceEditor]\r\n";
const char kKeysTop[] =
    "\r\n; ---- KEYS ----\r\n"
    "; Letters, digits, F1 to F24, Num0 to Num9, NumPlus, NumMinus, Space, Tab, Shift, Ctrl, Alt, CapsLock,\r\n"
    "; Insert, Delete, Home, End, PageUp, PageDown, Up, Down, Left, Right, Comma, Period, Semicolon, Quote,\r\n"
    "; Slash, Backslash, Grave, Minus, Equals, [ and ]\r\n"
    ";   KeyPlay=P              one key\r\n"
    ";   KeyClipStart=[, Home   either of two\r\n"
    ";   KeyUndo=Ctrl+Z         with Ctrl, Shift or Alt held\r\n"
    ";   KeyMusic=None          off\r\n"
    "; The arrows, Enter and Esc always work the menus.\r\n\r\n";
const char kPadTop[] =
    "\r\n; ---- CONTROLLER ----\r\n"
    "; A, B, X, Y, LB, RB, LT, RT, L3 and R3 (the sticks pressed in), DPadUp, DPadDown, DPadLeft, DPadRight,\r\n"
    "; Menu, View. Join buttons with +, the one pressed last at the end: LT+LB. None turns one off.\r\n"
    "; The D-pad, A and B always work the menus.\r\n\r\n";

struct Line { std::string key, value; bool used = false; };

std::string trim(const std::string &s) {
  size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
  return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

std::string iniPath() { return paths::root() + "\\ViceEditor.ini"; }

bool readAll(const std::string &path, std::string &out) {
  FILE *f = fopen(path.c_str(), "rb");
  if (!f) return false;
  char b[4096];
  size_t n;
  while ((n = fread(b, 1, sizeof(b), f)) > 0) out.append(b, n);
  bool ok = !ferror(f);
  fclose(f);
  return ok;
}

} // namespace

bool merge(const std::string &old, std::string &out) {
  std::vector<Line> have;
  std::string others; // other sections, as they are
  int section = 0;    // 1 ours, 2 another's
  for (size_t at = 0; at < old.size();) {
    size_t nl = old.find('\n', at);
    std::string line = trim(old.substr(at, nl == std::string::npos ? std::string::npos : nl - at));
    at = nl == std::string::npos ? old.size() : nl + 1;
    if (!line.empty() && line[0] == '[') section = _stricmp(line.c_str(), "[ViceEditor]") == 0 ? 1 : 2;
    if (section == 2) others += line + "\r\n";
    size_t eq = line.find('=');
    if (section != 1 || line.empty() || line[0] == ';' || line[0] == '#' || line[0] == '[' || eq == std::string::npos) continue;
    Line l;
    l.key = trim(line.substr(0, eq));
    l.value = trim(line.substr(eq + 1));
    bool twice = false; // Windows reads the first
    for (const Line &h : have) twice = twice || _stricmp(h.key.c_str(), l.key.c_str()) == 0;
    if (!twice) have.push_back(l);
  }

  bool missing = false;
  auto put = [&](const char *key, const char *def) {
    std::string v = def;
    bool found = false;
    for (Line &h : have)
      if (_stricmp(h.key.c_str(), key) == 0) { v = h.value; h.used = found = true; }
    missing = missing || !found;
    out += std::string(key) + "=" + v + "\r\n";
  };

  out = kTop;
  for (const Item &i : kSettings) {
    if (!i.key) { out += std::string("\r\n; ---- ") + i.note + " ----\r\n"; continue; }
    out += std::string("; ") + i.note + "\r\n";
    put(i.key, i.def);
  }
  const binds::Def *d = binds::defs();
  out += kKeysTop;
  for (int i = 0; i < int(binds::Act::Count); ++i) {
    if (!d[i].keySetting) continue;
    out += std::string("; ") + d[i].what + "\r\n";
    put(d[i].keySetting, d[i].key);
  }
  out += kPadTop;
  for (int i = 0; i < int(binds::Act::Count); ++i) {
    if (!d[i].padSetting) continue;
    out += std::string("; ") + d[i].what + "\r\n";
    put(d[i].padSetting, d[i].pad);
  }
  bool title = false;
  for (const Line &h : have) {
    if (h.used) continue;
    if (!title) out += "\r\n; ---- OTHER ----\r\n";
    title = true;
    out += h.key + "=" + h.value + "\r\n";
  }
  if (!others.empty()) out += "\r\n" + others;
  return missing;
}

void ensure() {
  const std::string path = iniPath(), tmp = path + ".tmp", bak = path + ".bak";
  std::string old, out;
  const bool there = paths::exists(path);
  if (there && !readAll(path, old)) return;
  if (old.size() >= 2 && ((unsigned char)old[0] == 0xFF || (unsigned char)old[0] == 0xFE)) return; // UTF-16: Windows reads it, leave it
  bool bom = old.compare(0, 3, "\xEF\xBB\xBF") == 0; // Windows would miss [ViceEditor] behind it
  if (bom) old.erase(0, 3);
  if (!merge(old, out) && !bom) return;

  FILE *f = fopen(tmp.c_str(), "wb");
  if (!f) { game::log("ViceEditor.ini couldn't be written"); return; }
  bool ok = fwrite(out.data(), 1, out.size(), f) == out.size();
  ok = fclose(f) == 0 && ok;
  if (ok && there) ok = CopyFileA(path.c_str(), bak.c_str(), FALSE) != 0;
  if (ok) ok = MoveFileExA(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
  if (!ok) DeleteFileA(tmp.c_str());
  game::log(ok ? (there ? "ViceEditor.ini: added the settings it lacked" : "ViceEditor.ini written") : "ViceEditor.ini couldn't be written");
}

} // namespace ve::inifile
