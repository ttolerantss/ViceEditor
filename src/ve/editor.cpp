// ViceEditor - the editor's screens (see editor.h).
#include "editor.h"
#include "radio.h"
#include "actions.h"
#include "../logfile.h"
#include "basis.h"
#include "binds.h"
#include "camdrive.h"
#include "camera.h"
#include "capture.h"
#include "effects.h"
#include "exporter.h"
#include "framing.h"
#include "held.h"
#include "hudhide.h"
#include "input.h"
#include "lang.h"
#include "lens.h"
#include "nat.h"
#include "paths.h"
#include "playervis.h"
#include "posehook.h"
#include "project.h"
#include "recorder.h"
#include "replay.h"
#include "session.h"
#include "sound.h"
#include "thumbs.h"
#include "timeline.h"
#include "updates.h"
#include "version.h"
#include "film.h"
#include "music.h"
#include "vui.h"
#include "world.h"
#include "wrap.h"

#include <map>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <functional>
#include <string>
#include <vector>
#ifndef _WIN32
#include "linux/platform.h"
#endif

namespace ve::editor {
namespace {

using namespace vui;
using lang::tr;
using lang::trf;

// ---- Input -------------------------------------------------------------------
enum Pad : unsigned short {
  DUp = 0x0001, DDown = 0x0002, DLeft = 0x0004, DRight = 0x0008, Start = 0x0010, Back = 0x0020,
  LS = 0x0040, RS = 0x0080, LB = 0x0100, RB = 0x0200, A = 0x1000, B = 0x2000, X = 0x4000, Y = 0x8000
};

// Pressed now, or held long enough to repeat. Up and down go at the game's own
// pace: the first repeat half a second in, then one every 150 ms.
struct Repeat {
  double first = 0.35, every = 0.055;
  double since = -1, next = 0;
  bool step(bool down) {
    double now = game::now();
    if (!down) { since = -1; return false; }
    if (since < 0) { since = now; next = now + first; return true; }
    if (now >= next) { next = now + every; return true; }
    return false;
  }
};
Repeat g_rUp{0.5, 0.15}, g_rDown{0.5, 0.15}, g_rLeft{0.35, 0.075}, g_rRight{0.35, 0.075}, g_rScrubL, g_rScrubR;

bool up() { return g_rUp.step((input::keyDown(VK_UP) && !binds::flightKey(VK_UP)) || input::padDown(DUp)); }
bool down() { return g_rDown.step((input::keyDown(VK_DOWN) && !binds::flightKey(VK_DOWN)) || input::padDown(DDown)); }
bool left() { return g_rLeft.step((input::keyDown(VK_LEFT) && !binds::flightKey(VK_LEFT)) || input::padDown(DLeft)); }
bool right() { return g_rRight.step((input::keyDown(VK_RIGHT) && !binds::flightKey(VK_RIGHT)) || input::padDown(DRight)); }
// The pointer, in the interface's own coordinates. Off while the camera is
// being flown (the mouse aims it) and while the interface is hidden.
struct Pointer {
  bool on = false, seen = false; // seen: moved since the keys or pad were last used
  bool moved = false, down = false, pressed = false;
  float x = 0, y = 0;
} g_ptr;
bool over(float x, float y, float w, float h) {
  return g_ptr.on && g_ptr.seen && g_ptr.x >= x && g_ptr.x < x + w && g_ptr.y >= y && g_ptr.y < y + h;
}
// A prompt clicked in the bottom row counts as its key, on the next frame.
std::string g_hit, g_hitNext;
bool hit(const char *label) { return g_hit == label; }

bool accept() {
  return input::keyPressed(VK_RETURN) || input::padPressed(A) || hit("Select") || hit("Continue") || hit("Toggle") ||
         hit("Load") || hit("Rename") || hit("Yes");
}
float g_openedAt = 0;
// Back is ignored for half a second after opening: the pause menu is closed by
// a synthetic Esc that may land after the editor is already up.
bool back() {
  if (ve::vui::time() - g_openedAt < 0.5f) return false;
  return input::keyPressed(VK_ESCAPE) || input::keyPressed(VK_BACK) || input::padPressed(B) || hit("Back") ||
         hit("Exit ViceEditor") || hit("No");
}
bool padConnected() { return input::padInUse(); }
std::string g(const char *key, const char *pad) { return tr(padConnected() ? pad : key, "key"); }
using binds::Act;
std::string keyOf(Act a) { return tr(binds::keyLabel(a), "key"); }
std::string g(Act a) { return padConnected() ? tr(binds::padLabel(a), "key") : keyOf(a); }
std::string g(Act a, Act b) { return g(a) + " " + g(b); }
std::string moveKeys() { // "WASD"
  std::string k[] = {binds::keyLabel(Act::Forward), binds::keyLabel(Act::Left), binds::keyLabel(Act::Back), binds::keyLabel(Act::Right)}, s;
  bool letters = true;
  for (const std::string &one : k) letters = letters && one.size() == 1;
  for (const std::string &one : k) s += (s.empty() || letters ? "" : " ") + one;
  return s;
}

std::string turnKeys() {
  const std::string l = binds::keyLabel(Act::TurnLeft), r = binds::keyLabel(Act::TurnRight), u = binds::keyLabel(Act::TurnUp), d = binds::keyLabel(Act::TurnDown);
  return l == "Left" && r == "Right" && u == "Up" && d == "Down" ? tr("Arrows", "key") : tr(l, "key") + " " + tr(r, "key") + " " + tr(u, "key") + " " + tr(d, "key");
}

// ---- State -------------------------------------------------------------------
enum class Screen { Main, NewName, NewClips, AddClips, LoadProject, Clips, Project, Busy, Confirm };
Screen g_screen = Screen::Main;
bool g_musicOn = true; // MenuMusic
bool g_open = false;
int g_focus = 0, g_scroll = 0;
float g_screenAt = 0;

Project g_project;
std::vector<Clip> g_clipList;           // headers
std::vector<Project> g_projectList;
std::vector<int> g_picked;              // how many times each clip goes into the project
std::string g_nameBuf;
std::string g_message;                  // a line under the panel (errors, "saved")
double g_messageUntil = 0;

// Confirm dialog.
std::string g_confirmText;
std::function<void()> g_confirmYes;
Screen g_confirmReturn = Screen::Main;

// Project view.
int g_tab = 0, g_row = 0;
float g_t = 0;                          // playhead (clip time)
bool g_playing = false;
bool g_hideUi = false;
float g_hideUiAt = -10.f;
bool g_hidePlayer = false; // the player's character left out of the shot
bool g_autoFocus = false;
bool g_moveLight = false;  // Move Light: the same controls move the chosen light, the camera stays
bool g_editCam = false;    // Edit Camera: the mouse, keys and sticks fly the camera; off, the mouse is a pointer
int g_light = 0;
CamMode g_newMode = CamMode::Free;
int g_newTarget = -1;
Transition g_newTransition = Transition::Smooth;
// What the menu edits when no keyframe is under the playhead: the clip's own
// look. It was one for the whole editor, so a filter showed up on every clip.
Settings &lookHere() {
  static Settings s_none;
  ProjectClip *pc = session::pclip();
  return pc ? pc->look : s_none;
}
exporter::Options g_export;
camtrack::Pose g_lastPose;

// The game's state when the editor opened, put back on close.
struct Saved {
  int hour = 12, minute = 0;
  uint32_t weather = 0;
  bool stream = false, menuOpen = false;
  float worldScale = 1.f;
  int follow = 0;
  float speed = 1.f, fov = 50.f, roll = 0.f;
} g_saved;

void say(const std::string &m, float seconds = 3.f) {
  g_message = tr(m, "say");
  g_messageUntil = game::now() + seconds;
}

void go(Screen s) {
  g_screen = s;
  g_focus = 0;
  g_scroll = 0;
  g_screenAt = vui::time();
}

std::string fmtTime(float s) {
  if (s < 0) s = 0;
  int m = int(s) / 60;
  char b[32];
  snprintf(b, sizeof(b), "%02d:%05.2f", m, s - float(m * 60));
  return b;
}

std::string fmtDate(int64_t unix) {
  time_t t = time_t(unix);
  tm lt{};
  localtime_s(&lt, &t);
  char b[48];
  strftime(b, sizeof(b), "%d %b %Y  %H:%M", &lt);
  return b;
}

// ---- The world while the menus show -------------------------------------------
// The world's clock: SET_TIME_SCALE, and Simple Camera's own value so its
// free camera moves on wall-clock time while the world is held.
void holdWorld(float scale) {
  g_WorldTimeScale = scale;
  nat::timeScale(scale);
}

void parkWorld() {
  // De-render: freeze the world, no population, look at the sky behind the menu.
  session::keepClean();
  nat::timeScale(0.0f);
  if (!g_FreeCamActive) {
    g_HidePlayer = false;
    InitFreeCamera();
  }
  Vector3 p = nat::coords(game::playerPed());
  FreeCam_SetPose(p.x, p.y, p.z + 300.f, 89.f, 0.f, 0.f, 30.f);
  SequencePushToEngine(0.f);
}

// ---- Shared drawing -----------------------------------------------------------
float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
float fadeIn(float since, float dur = 0.2f) { return fminf(1.f, (vui::time() - since) / dur); }

// Words into at most maxLines lines of width w; the last line ends in an ellipsis if it runs over.
std::vector<std::string> wrapLines(const std::string &s, float px, float w, size_t maxLines) {
  std::vector<std::string> out;
  std::string line;
  for (const wrap::Word &w0 : wrap::words(s)) {
    const std::string tryLine = line.empty() ? w0.text : line + (w0.space || w0.newline ? " " : "") + w0.text;
    if (line.empty() || measure(tryLine, Font::Regular, px) <= w) {
      line = tryLine;
      continue;
    }
    out.push_back(line);
    if (out.size() == maxLines) { // no room: put the rest on the last line, cut
      out.back() = fit(tryLine + s.substr(w0.end), Font::Regular, px, w);
      return out;
    }
    line = w0.text;
  }
  if (!line.empty()) out.push_back(line);
  for (auto &l : out) l = fit(l, Font::Regular, px, w);
  return out;
}

float glyphWidth(const std::string &label, float px) {
  return std::max(measure(label, Font::Condensed, px) + 12.f, px * 1.4f);
}

// Known by their English label, shown in the language on screen.
void hintsBar(const std::vector<std::pair<std::string, std::string>> &hints, bool overScene = false) {
  // Right to left, like the game's prompt row (image 2).
  float x = W() - 64.f, y = H() - 64.f, gap = 28.f;
  float all = -gap;
  for (const auto &h : hints) all += glyphWidth(h.second, 18.f) + 10.f + measure(lang::upper(tr(h.first, "prompt")), Font::Heavy, 20.f) + gap;
  if (hints.size() > 1 && all > W() - 128.f) { // longer words than English: closer together
    const float tight = fmaxf(12.f, gap - (all - (W() - 128.f)) / float(hints.size() - 1));
    all -= (gap - tight) * float(hints.size() - 1);
    gap = tight;
  }
  if (overScene) // white on a bright road can't be read: ink behind it
    rect(x - all - 16.f, y - 7.f, all + 32.f, 40.f, withAlpha(col::Ink, 0.8f), 4.f);
  for (const auto &h : hints) {
    float w = hint(x, y, tr(h.first, "prompt"), h.second);
    if (g_ptr.pressed && over(x - w - 8.f, y - 10.f, w + 16.f, 46.f)) g_hitNext = h.first;
    x -= w + gap;
  }
}

// The wordmark: "Vice" in the game's script face (Rage Italic) in the accent
// pink, "Editor" in Art Deco Bold in white, on one baseline. Ascents from
// typography.md (per 1024 em): Art Deco 1044.5, Rage Italic 887.8.
void wordmark(float x, float baseline) {
  const float scriptPx = 52.f, boldPx = 30.f;
  // Rage's letters sit lower in its box than its ascent suggests: in game "Editor"
  // read about 8 px high (12-21), so it drops by that much onto Vice's baseline.
  float vy = baseline - scriptPx * (887.8f / 1024.f), ey = baseline - boldPx * (1044.5f / 1024.f) + 8.f;
  text("Vice", x, vy, Font::Script, scriptPx, col::Accent);
  text("Editor", x + measure("Vice", Font::Script, scriptPx) + 10.f, ey, Font::Bold, boldPx, col::Text);
}

void header(const char *title, const char *sub) {
  wordmark(96.f, 95.f);
  text(tr(title, "title"), 96.f, 100.f, Font::Heavy, 64.f, col::Text);
  if (sub && *sub) text(sub, 96.f, 176.f, Font::Regular, 24.f, col::TextMed);
  themeDivider(96.f, 220.f, W() - 192.f);
}

void messageLine(float x, float y) {
  if (!g_message.empty() && game::now() < g_messageUntil) text(g_message, x, y, Font::Regular, 22.f, col::Warning);
}

// The picture of a clip or project, or a plate where one is missing.
void picture(const std::string &of, float x, float y, float w, float h, float a) {
  plate(x, y, w, h, a);
  if (uint32_t s = thumbs::stamp(of)) image(thumbs::fileFor(of), s, x, y, w, h, a);
  else playIcon(x + w * 0.5f, y + h * 0.5f, h * 0.45f, 0.35f * a);
}

constexpr float kListRow = 68.f; // from one row to the next

// Scrolls so the focused row shows. Moving with the keys keeps two more rows in
// view beyond it, as the game's lists do.
void followFocus(int &scroll, int focus, int n, int visible, int moved) {
  const int lo = moved < 0 ? std::max(focus - 2, 0) : focus, hi = moved > 0 ? std::min(focus + 2, n - 1) : focus;
  if (lo < scroll) scroll = lo;
  if (hi >= scroll + visible) scroll = hi - visible + 1;
}

// A vertical list in the pause-menu blade. Returns the clicked index or -1.
// twoClicks: the first click picks a row, a second one accepts it (lists where
// other prompts act on the picked row, so passing over it must not pick it).
int list(const std::vector<std::string> &items, const std::vector<std::string> *right, float x, float y, float w,
         int visible, const std::vector<bool> *checks = nullptr, bool twoClicks = false,
         const std::vector<std::string> *pictures = nullptr) {
  const float rowH = kListRow - 4.f; // the game's 64 px rows, close together on plates as in the Rockstar Editor
  int n = int(items.size());
  if (n == 0) return -1;
  int moved = 0;
  if (up()) { g_focus = (g_focus + n - 1) % n; moved = -1; }
  if (down()) { g_focus = (g_focus + 1) % n; moved = 1; }
  g_focus = std::min(std::max(g_focus, 0), n - 1);
  int clicked = -1;
  if (over(x, y, w + 20.f, float(visible) * (rowH + 4.f))) {
    if (int wheel = input::mouseWheel()) {
      g_scroll = std::min(std::max(g_scroll - wheel, 0), std::max(0, n - visible));
      g_focus = std::min(std::max(g_focus, g_scroll), g_scroll + visible - 1);
    }
    int i = g_scroll + int((g_ptr.y - y) / (rowH + 4.f));
    if (i < n) {
      if (g_ptr.pressed && (!twoClicks || i == g_focus)) clicked = i;
      if (g_ptr.pressed || (g_ptr.moved && !twoClicks)) g_focus = i;
    }
  }
  followFocus(g_scroll, g_focus, n, visible, moved);
  for (int i = g_scroll; i < n && i < g_scroll + visible; ++i) {
    float ry = y + float(i - g_scroll) * (rowH + 4.f);
    // Rows come in one after another, 33 ms apart, from 10 px to the left.
    const float a = clampf((vui::time() - g_screenAt - float(i - g_scroll) * 0.033f) / 0.1f, 0.f, 1.f);
    const float rx = x - 10.f * (1.f - easeSnap(a));
    plate(rx, ry, w, rowH, a);
    const uint32_t full = row(rx, ry, w, rowH, i == g_focus, true, a);
    const uint32_t tc = withAlpha(i == g_focus ? full : col::TextHigh, a);
    float tx = rx + 16.f;
    if (checks) {
      bool on = (*checks)[size_t(i)];
      outline(tx, ry + 20.f, 24.f, 24.f, withAlpha(tc, (i == g_focus ? 0.8f : 0.4f) * a), 1.5f, 3.f);
      if (on) rect(tx + 5.f, ry + 25.f, 14.f, 14.f, withAlpha(i == g_focus ? col::TextDark : col::Accent, a), 2.f);
      tx += 40.f;
    }
    if (pictures) { // 16:9, as high as the row allows
      picture((*pictures)[size_t(i)], tx, ry + 5.f, 96.f, 54.f, a);
      tx += 112.f;
    }
    const float side = right ? measure((*right)[size_t(i)], Font::Regular, 24.f) + 32.f : 16.f;
    text(fit(items[size_t(i)], Font::Regular, 26.f, x + w - tx - side), tx, ry + 16.f, Font::Regular, 26.f, tc);
    if (right && i < int(right->size()))
      text((*right)[size_t(i)], rx + w - 16.f, ry + 18.f, Font::Regular, 24.f, i == g_focus ? tc : withAlpha(col::TextMed, a), Right);
  }
  if (n > visible) { // scroll bar nub (CONTROL_SCROLLBAR_NUB: white 20%, radius 8)
    float th = float(visible) * (rowH + 4.f);
    float nubH = th * float(visible) / float(n);
    rect(x + w + 10.f, y + th * float(g_scroll) / float(n), 6.f, nubH, withAlpha(col::Text, 0.2f), 3.f);
  }
  return clicked >= 0 ? clicked : (accept() ? g_focus : -1);
}

void infoPanel(float x, float y, float w, float h, const char *title, const std::string &body) {
  plate(x, y, w, h);
  text(fit(title, Font::Condensed, 36.f, w - 64.f), x + 32.f, y + 24.f, Font::Condensed, 36.f, col::Text);
  themeDivider(x + 32.f, y + 76.f, w - 64.f);
  // Word-wrap the body.
  float lineY = y + 96.f, maxW = w - 64.f;
  std::string lineS;
  auto flush = [&] {
    text(lineS, x + 32.f, lineY, Font::Regular, 24.f, col::TextHigh);
    lineY += 34.f;
    lineS.clear();
  };
  bool any = false;
  for (const wrap::Word &word : wrap::words(body)) {
    const std::string trial = lineS.empty() ? word.text : lineS + (word.space ? " " : "") + word.text;
    if (any && (word.newline || (!lineS.empty() && measure(trial, Font::Regular, 24.f) > maxW))) {
      flush();
      lineS = word.text;
    } else {
      lineS = trial;
    }
    any = true;
  }
  if (!lineS.empty()) flush();
}

// Where the menus with pictures put things: the list, then a 16:9 picture with
// the details under it, both ending level with the list.
struct Columns { float bx = 96.f, by = 240.f, bw, px, pw, ph; };
Columns columns() {
  Columns c;
  c.bw = fmaxf(520.f, W() - 1008.f);
  c.px = c.bx + c.bw + 48.f;
  c.pw = W() - c.px - 96.f;
  c.ph = fminf(c.pw * 9.f / 16.f, 432.f);
  return c;
}
void preview(const Columns &c, const std::string &of, const char *title, const std::string &body) {
  const float a = fadeIn(g_screenAt), w = c.ph * 16.f / 9.f;
  picture(of, c.px + (c.pw - w) * 0.5f, c.by, w, c.ph, a);
  infoPanel(c.px, c.by + c.ph + 8.f, c.pw, 676.f - c.ph - 8.f, title, body);
}

// What a project's file says, read once until it changes.
const Project &contents(const Project &listed) {
  static std::vector<Project> s_read;
  for (Project &p : s_read)
    if (p.path == listed.path) {
      if (p.modified != listed.modified) {
        Project fresh;
        loadProject(listed.path, fresh);
        p = std::move(fresh);
        p.path = listed.path;
        p.modified = listed.modified;
      }
      return p;
    }
  Project fresh;
  loadProject(listed.path, fresh);
  fresh.path = listed.path;
  fresh.modified = listed.modified;
  s_read.push_back(std::move(fresh));
  return s_read.back();
}
// Its own picture, or until it has one, its first clip's that does.
std::string pictureOf(const Project &listed) {
  if (thumbs::stamp(listed.path)) return listed.path;
  for (const ProjectClip &c : contents(listed).clips)
    if (thumbs::stamp(c.path)) return c.path;
  return listed.path;
}

void confirm(const std::string &q, std::function<void()> yes) {
  g_confirmText = q;
  g_confirmYes = std::move(yes);
  g_confirmReturn = g_screen;
  go(Screen::Confirm);
}

// ---- Screens ------------------------------------------------------------------
void refreshClips() {
  g_clipList = listClips();
  g_picked.assign(g_clipList.size(), 0);
}

void openProject(Project p);

void screenMain() {
  backdrop();
  header("Main Menu", nullptr);
  static const char *items[] = {"Create New Project", "Load Project", "Clip Management", "Radio in Recordings", "Exit ViceEditor"};
  static const char *desc[] = {
      "Start a new project from your recorded clips. Name it, pick the clips, then place cameras, set the look and "
      "export.",
      "Continue a project you saved earlier.",
      "Review, rename and delete the clips you have recorded. Clips are kept in the ViceEditor\\Clips folder next to "
      "the mod.",
      "Per Clip: your car's radio is silent while a clip records, and the clip remembers the station. In a project, each "
      "clip can then have it back, get another station, or none.\n\nRecorded: you hear the radio while recording, and it "
      "stays in the clip's sound for good.",
      "Leave ViceEditor and go back to the game."};
  std::vector<std::string> v;
  for (const char *item : items) v.push_back(tr(item, "menu"));
  float bx = 96.f, by = 240.f, bw = 544.f;
  static bool s_radio = paths::iniInt("RadioPerClip", 1) == 1;
  const std::vector<std::string> values = {"", "", "", tr(s_radio ? "Per Clip" : "Recorded", "value"), ""};
  int pick = list(v, &values, bx, by, bw, 8);
  float px = bx + bw + 48.f;
  std::string body = tr(desc[g_focus], "about");
  if (g_focus == 2 || g_focus == 0) {
    body += "\n\n" + trf("{count} clips recorded. Record with {key}.", {{"count", std::to_string(g_clipList.size())}, {"key", recorder::keyName()}});
  }
  infoPanel(px, by, W() - px - 96.f, 520.f, v[size_t(g_focus)].c_str(), body);
  messageLine(px, by + 540.f);
  static const std::string s_vise = logfile::viseRelease();
  if (updates::isNewer(VICEEDITOR_NEEDS_VISE, s_vise)) {
    text(trf("Your VISE is out of date ({version})", {{"version", s_vise}}), bx, H() - 288.f, Font::Bold, 24.f, col::Accent);
    text(trf("ViceEditor needs VISE {version} or later. Some things may not work until you update it.", {{"version", VICEEDITOR_NEEDS_VISE}}), bx, H() - 254.f, Font::Regular, 20.f, col::TextMed);
  }
  else if (!pose::active()) { // refused by VISE, or another game build: people would slide about without moving
    text(tr("Character animation is off", "text"), bx, H() - 288.f, Font::Bold, 24.f, col::Accent);
    text(tr("Clips will record and play without body movement. ViceEditor.log says why.", "text"), bx, H() - 254.f, Font::Regular, 20.f, col::TextMed);
  }
  const std::string newer = updates::newer();
  if (!newer.empty()) {
    text(trf("Update available: {version}", {{"version", newer}}), bx, H() - 204.f, Font::Bold, 24.f, col::Accent);
    text(trf("You have {version}. Get it from ViceEditor's Releases page on GitHub.", {{"version", VICEEDITOR_VERSION}}), bx, H() - 170.f, Font::Regular, 20.f, col::TextMed);
  }
  std::vector<std::pair<std::string, std::string>> hints = {{"Select", g("Enter", "A")}, {"Exit ViceEditor", g("Esc", "B")}};
  if (music::any()) {
    hints.push_back({g_musicOn ? "Music Off" : "Music On", g(Act::Music)});
    if (binds::pressed(Act::Music) || hit("Music Off") || hit("Music On")) {
      g_musicOn = !g_musicOn;
      paths::iniSet("MenuMusic", g_musicOn ? "1" : "0");
    }
  }
  hintsBar(hints);
  if (pick == 0) {
    refreshClips();
    if (g_clipList.empty()) { say("No clips yet. Record one in the game first."); return; }
    char name[32];
    snprintf(name, sizeof(name), "Project %zu", listProjects().size() + 1);
    g_nameBuf = name;
    go(Screen::NewName);
  } else if (pick == 1) {
    g_projectList = listProjects();
    go(Screen::LoadProject);
  } else if (pick == 2) {
    refreshClips();
    go(Screen::Clips);
  } else if (pick == 3) {
    s_radio = !s_radio;
    paths::iniSet("RadioPerClip", s_radio ? "1" : "0");
  } else if (pick == 4 || back()) {
    close();
  }
}

void typeInto(std::string &s, size_t max) {
  bool shift = input::keyDown(VK_SHIFT);
  for (int vk = 'A'; vk <= 'Z'; ++vk)
    if (input::keyPressed(vk) && s.size() < max) s.push_back(char(shift ? vk : vk + 32));
  for (int vk = '0'; vk <= '9'; ++vk)
    if (input::keyPressed(vk) && s.size() < max) s.push_back(char(vk));
  if (input::keyPressed(VK_SPACE) && s.size() < max) s.push_back(' ');
  if (input::keyPressed(VK_OEM_MINUS) && s.size() < max) s.push_back(shift ? '_' : '-');
  if (input::keyPressed(VK_BACK) && !s.empty()) s.pop_back();
}

void screenNewName() {
  backdrop();
  header("Create New Project", tr("Name your project.", "text").c_str());
  typeInto(g_nameBuf, 40);
  float x = 96.f, y = 240.f, w = 720.f;
  plate(x, y, w, 96.f);
  bool caret = fmodf(vui::time(), 1.f) < 0.55f;
  text(g_nameBuf + (caret ? "|" : " "), x + 32.f, y + 28.f, Font::Bold, 32.f, col::Text);
  divider(x + 32.f, y + 76.f, w - 64.f);
  text(tr("Type a name. Controller: the suggested name is used.", "text"), x, y + 120.f, Font::Regular, 22.f, col::TextMed);
  hintsBar({{"Continue", g("Enter", "A")}, {"Back", g("Esc", "B")}});
  if (accept()) {
    std::string clean = paths::safeFileName(g_nameBuf);
    if (paths::exists(projectPath(clean))) { say("A project with that name exists already."); return; }
    g_nameBuf = clean;
    go(Screen::NewClips);
  } else if (input::keyPressed(VK_ESCAPE) || input::padPressed(B) || hit("Back")) {
    go(Screen::Main);
  }
}

// The clips to choose from, each as many times as wanted. True once the choice
// is made, with the picked clips in the order listed.
bool pickClips(const char *action, const char *order, std::vector<ProjectClip> &out) {
  constexpr int kMost = 20;
  std::vector<std::string> names, info, pics;
  std::vector<bool> checks;
  int count = 0;
  for (size_t i = 0; i < g_clipList.size(); ++i) {
    const Clip &c = g_clipList[i];
    names.push_back(c.name);
    info.push_back((g_picked[i] > 1 ? "x" + std::to_string(g_picked[i]) + "    " : "") + fmtTime(c.duration()));
    pics.push_back(c.path);
    checks.push_back(g_picked[i] > 0);
  }
  const Columns at = columns();
  const int pick = list(names, &info, at.bx, at.by, at.bw, 10, &checks, false, &pics);
  if (pick >= 0) g_picked[size_t(pick)] = g_picked[size_t(pick)] ? 0 : 1;
  const int step = int(right() || hit("More")) - int(left() || hit("Fewer"));
  if (!g_clipList.empty()) {
    int &times = g_picked[size_t(g_focus)];
    times = std::min(std::max(times + step, 0), kMost);
    for (int k : g_picked) count += k;
    const Clip &c = g_clipList[size_t(g_focus)];
    const std::string b = trf("Recorded {date}", {{"date", fmtDate(c.header.createdUnix)}}) + "\n" +
                          trf(times == 1 ? "Length {length}, used {count} time" : "Length {length}, used {count} times",
                              {{"length", fmtTime(c.duration())}, {"count", std::to_string(times)}}) + "\n" +
                          trf(count == 1 ? "{count} clip selected." : "{count} clips selected.", {{"count", std::to_string(count)}}) + " " + tr(order, "text");
    preview(at, c.path, c.name.c_str(), b);
  } else {
    text(tr("No clips yet. Record one in the game first.", "text"), at.bx, at.by, Font::Regular, 26.f, col::TextMed);
  }
  messageLine(at.bx, H() - 140.f);
  hintsBar({{action, g(Act::CreateProject)}, {"More", g("Right", "D-pad Right")}, {"Fewer", g("Left", "D-pad Left")},
            {"Toggle", g("Enter", "A")}, {"Back", g("Esc", "B")}});
  if (!binds::pressed(Act::CreateProject) && !hit(action)) return false;
  if (!count) { say("Pick at least one clip."); return false; }
  for (size_t i = 0; i < g_clipList.size(); ++i)
    for (int k = 0; k < g_picked[i]; ++k) {
      ProjectClip pc; // each its own: trim, speed, keyframes and look
      pc.path = g_clipList[i].path;
      pc.name = g_clipList[i].name;
      out.push_back(pc);
    }
  return true;
}

void screenNewClips() {
  backdrop();
  header("Select Clips", g_nameBuf.c_str());
  Project p;
  if (pickClips("Create Project", "They play in the order listed.", p.clips)) {
    p.name = g_nameBuf;
    p.path = projectPath(p.name);
    if (!p.save()) { say("Couldn't save the project file."); return; }
    openProject(p);
  } else if (back()) {
    go(Screen::NewName);
  }
}

void screenLoad() {
  backdrop();
  header("Load Project", nullptr);
  std::vector<std::string> names, dates, pics;
  for (const Project &p : g_projectList) {
    names.push_back(p.name);
    dates.push_back(fmtDate(p.modified));
    pics.push_back(p.path);
  }
  // Only the rows on screen are looked up: reading every project would hold up the menu.
  for (int i = std::max(0, g_scroll - 2); i < int(pics.size()) && i < g_scroll + 12; ++i) pics[size_t(i)] = pictureOf(g_projectList[size_t(i)]);
  const Columns at = columns();
  const float bx = at.bx, by = at.by;
  if (names.empty()) {
    text(tr("No saved projects.", "text"), bx, by, Font::Regular, 26.f, col::TextMed);
    hintsBar({{"Back", g("Esc", "B")}});
    if (back()) go(Screen::Main);
    return;
  }
  int pick = list(names, &dates, bx, by, at.bw, 10, nullptr, true, &pics);
  {
    const Project &p = g_projectList[size_t(g_focus)], &in = contents(p);
    std::string body = trf("Edited {date}", {{"date", fmtDate(p.modified)}}) + "\n" +
                       trf(in.clips.size() == 1 ? "{count} clip" : "{count} clips", {{"count", std::to_string(in.clips.size())}});
    std::string clipNames;
    for (const ProjectClip &c : in.clips) clipNames += (clipNames.empty() ? "" : ", ") + c.name;
    if (!clipNames.empty()) body += "\n" + fit(clipNames, Font::Regular, 24.f, at.pw - 68.f);
    preview(at, pictureOf(p), p.name.c_str(), body);
  }
  messageLine(bx, H() - 140.f);
  hintsBar({{"Delete", g(Act::Delete)}, {"Load", g("Enter", "A")}, {"Back", g("Esc", "B")}});
  if (pick >= 0) {
    Project p;
    if (!loadProject(g_projectList[size_t(pick)].path, p)) { say("That project file couldn't be read."); return; }
    openProject(p);
  } else if (binds::pressed(Act::Delete) || hit("Delete")) {
    std::string path = g_projectList[size_t(g_focus)].path, name = g_projectList[size_t(g_focus)].name;
    confirm(trf("Delete the project \"{name}\"? It goes to the Recycle Bin.", {{"name", name}}), [path] {
      deleteProject(path);
      g_projectList = listProjects();
    });
  } else if (back()) {
    go(Screen::Main);
  }
}

void screenClips() {
  backdrop();
  header("Clip Management", nullptr);
  std::vector<std::string> names, info, pics;
  for (const Clip &c : g_clipList) {
    names.push_back(c.name);
    info.push_back(fmtTime(c.duration()));
    pics.push_back(c.path);
  }
  const Columns at = columns();
  const float bx = at.bx, by = at.by, bw = at.bw;
  if (names.empty()) {
    text(trf("No clips yet. In the game, press {key} to start and stop recording.", {{"key", recorder::keyName()}}), bx, by, Font::Regular, 26.f, col::TextMed);
    hintsBar({{"Back", g("Esc", "B")}});
    if (back()) go(Screen::Main);
    return;
  }
  static bool renaming = false;
  static std::string newName;
  const float px = at.px;
  if (renaming) {
    typeInto(newName, 40);
    plate(px, by, W() - px - 96.f, 96.f);
    text(newName + (fmodf(vui::time(), 1.f) < 0.55f ? "|" : " "), px + 32.f, by + 28.f, Font::Bold, 32.f, col::Text);
    hintsBar({{"Rename", g("Enter", "A")}, {"Cancel", g("Esc", "B")}});
    if (accept()) {
      if (renameClip(g_clipList[size_t(g_focus)].path, newName)) refreshClips();
      else say("Couldn't rename (is the name taken?).");
      renaming = false;
    } else if (input::keyPressed(VK_ESCAPE) || input::padPressed(B) || hit("Cancel")) {
      renaming = false;
    }
    list(names, &info, bx, by, bw, 10, nullptr, false, &pics);
    return;
  }
  list(names, &info, bx, by, bw, 10, nullptr, true, &pics);
  const Clip &c = g_clipList[size_t(g_focus)];
  char rate[16];
  snprintf(rate, sizeof(rate), "%.0f", c.header.sampleRate);
  const std::string b = trf("Recorded {date}", {{"date", fmtDate(c.header.createdUnix)}}) + "\n" +
                        trf("Length {length}", {{"length", fmtTime(c.duration())}}) + "\n" +
                        trf("{entities} entities recorded, {samples} samples at {rate} per second.",
                            {{"entities", std::to_string(c.header.entityCount)}, {"samples", std::to_string(c.header.frameCount)}, {"rate", rate}});
  preview(at, c.path, c.name.c_str(), b);
  messageLine(bx, H() - 140.f);
  hintsBar({{"Delete", g(Act::Delete)}, {"Rename", g(Act::Rename)}, {"Back", g("Esc", "B")}});
  if (binds::pressed(Act::Delete) || hit("Delete")) {
    std::string path = c.path, name = c.name;
    confirm(trf("Delete the clip \"{name}\"? It goes to the Recycle Bin.", {{"name", name}}), [path] {
      deleteClip(path);
      refreshClips();
    });
  } else if (binds::pressed(Act::Rename) || hit("Rename")) {
    renaming = true;
    newName = c.name;
  } else if (back()) {
    go(Screen::Main);
  }
}

void screenConfirm() {
  if (g_confirmReturn == Screen::Project && session::isOpen()) { // over the shot, held still
    session::setInput(false);
    session::show(g_t, false, true);
  } else {
    backdrop();
  }
  // The game's modal: everything above dimmed, the question in an ink band along the bottom.
  const float a = easeSnap(fadeIn(g_screenAt)), y = 790.f, x = 96.f, w = W() - 192.f;
  rect(0, 0, W(), y, withAlpha(0x000000FFu, 0.5f * a));
  rect(0, y, W(), H() - y, col::Ink);
  rect(0, y, W(), 1.5f, withAlpha(col::Text, 0.20f));
  text(tr("Are you sure?", "text"), x, y + 40.f, Font::Condensed, 56.f, withAlpha(col::Text, a));
  themeDivider(x, y + 122.f, 645.f);
  const std::vector<std::string> lines = wrapLines(g_confirmText, 26.f, w, 2);
  for (size_t i = 0; i < lines.size(); ++i) text(lines[i], x, y + 142.f + 32.f * float(i), Font::Regular, 26.f, withAlpha(col::TextHigh, a));
  hintsBar({{"Yes", g("Enter", "A")}, {"No", g("Esc", "B")}});
  if (accept()) {
    auto f = g_confirmYes;
    g_screen = g_confirmReturn;
    if (f) f();
  } else if (back()) {
    g_screen = g_confirmReturn;
  }
}

// ---- Project view -------------------------------------------------------------
bool g_focusGuide = false;            // the Focus Guide row
std::map<std::string, radio::Moment> g_radioNotes; // by clip
bool g_getRadio = false; // asked for in the menu, done once its frame is over
radio::Moment &noteOf(const std::string &clip) { // read once while the editor is open
  auto it = g_radioNotes.find(clip);
  if (it == g_radioNotes.end()) it = g_radioNotes.emplace(clip, radio::read(clip)).first;
  return it->second;
}
uint32_t stationFor(const ProjectClip &pc) { return pc.radio < 0 ? noteOf(pc.path).station : uint32_t(pc.radio); }
bool radioReady(const ProjectClip &pc) {
  static std::string s_path;
  static ULONGLONG s_at = 0;
  static bool s_has = false;
  const std::string file = radio::soundFor(pc.path, pc.radio);
  if (file != s_path || GetTickCount64() >= s_at) {
    s_path = file;
    s_at = GetTickCount64() + 500;
    s_has = GetFileAttributesA(file.c_str()) != INVALID_FILE_ATTRIBUTES;
  }
  return s_has;
}

struct Row {
  std::string label, desc;
  std::function<std::string()> value; // shown right
  std::function<float()> slider;      // 0..1 when a slider, else null
  std::function<void(int)> adjust;    // left/right
  std::function<void()> activate;     // accept
  std::function<void(float)> set;     // 0..1, dragging the slider with the mouse
  std::function<bool()> toggle;       // a switch: drawn as one, value() on its second line
  std::function<std::pair<int, int>()> count; // a stepper: which of how many, on its second line with the arrows
  bool noUndo = false;                // changes nothing in the project (or saves its own undo step)
};

bool g_blurPreview = false; // motion blur while playing in the editor
CamMode g_lastMode = CamMode::Free; // the live mode and target last frame (see screenProject)
int g_lastTarget = -1;
const Settings *g_rollOf = nullptr; // whose Roll the camera was last turned by; null: take the camera as it is
std::string g_loadingName; // the clip being placed, shown over the loading bar

// Loading: the bar runs along the bottom of the page, the clip's name just above it.
void progressLoading(float k) {
  input::keepAlive(); // Esc still can't reach the pause menu
  vui::beginFrame();
  backdrop();
  header("Loading", tr("Placing the scene...", "text").c_str());
  k = k < 0 ? 0 : (k > 1 ? 1 : k);
  const float x = 96.f, w = W() - 192.f, y = H() - 96.f;
  std::string label = g_loadingName.empty() ? tr("Loading Clip", "text") : trf("Loading {name}", {{"name", g_loadingName}});
  text(fit(label, Font::Condensed, 26.f, w - 120.f), x, y - 44.f, Font::Condensed, 26.f, col::Text);
  text(std::to_string(int(k * 100.f + 0.5f)) + "%", x + w, y - 44.f, Font::Mono, 24.f, col::TextMed, Right);
  rect(x, y, w, 4.f, withAlpha(col::Text, 0.3f));
  rect(x, y, w * k, 4.f, col::Accent);
  vui::endFrame();
  vui::beginFrame(); // whatever is drawn next starts clean
}

// Remember where the camera is before leaving a clip that has no keyframes to
// hold it: coming back, or exporting, starts from there.
void keepView() {
  ProjectClip *pc = session::pclip();
  if (!pc || !session::clip() || !pc->keys.empty()) return;
  Vector3 cp;
  float p = 0, y = 0;
  session::cameraState(cp, p, y);
  Settings s;
  s.fov = g_CamFOV;
  s.roll = g_CamRoll;
  pc->viewGame = session::gameCamera();
  pc->view = camtrack::capture(cp, p, y, s, g_newMode, g_newTarget, g_t);
  pc->hasView = true;
}

// The camera a clip opens with at the playhead: its keyed camera, or with no
// keys, as it was left, or behind the player.
void placeCamera() {
  camtrack::Pose p;
  const ProjectClip &pc = *session::pclip();
  if (pc.keys.empty() && pc.hasView && !(pc.viewGame && session::hasGameCamera())) {
    g_newMode = g_lastMode = pc.view.mode; // the view is right already: no jump to the target
    g_newTarget = g_lastTarget = pc.view.target;
    g_rollOf = nullptr;
    session::setGameCamera(false);
    session::setLiveKey(pc.view, g_t);
    SequencePushToEngine(0.f);
    return;
  }
  if (session::gameCamera() && session::recordedCamera(g_t, p)) {
    say("The camera as recorded. Turn on Edit Camera to take it over.", 4.f);
  } else if (!camtrack::evaluate(*session::pclip(), g_t, p)) {
    if (!session::defaultCamera(g_t, p)) return;
    p.s = lookHere();
  } else {
    lookHere() = p.s; // between keyframes, the menu shows and starts from their blend
  }
  session::setCamera(p);
  SequencePushToEngine(0.f); // there from the first frame shown
}

// Close behind and a little above a target (target -1 = the player): a few
// metres for a person, farther for a car. Used when the camera starts
// following one, so it doesn't keep the free camera's far-off offset.
void placeNear(int target) {
  int id = -1;
  EntityKind kind = EntityKind::Player;
  for (const auto &tg : replay::targets())
    if ((target < 0 && tg.kind == EntityKind::Player) || (target >= 0 && int(tg.id) == target)) {
      id = int(tg.id);
      kind = tg.kind;
      break;
    }
  Vector3 tp;
  float th = 0;
  if (id < 0 || !replay::targetPose(uint32_t(id), g_t, tp, th)) return;
  bool car = kind == EntityKind::Vehicle || session::ridingAt(uint32_t(id), g_t); // someone driving: frame the car
  float back = car ? 6.5f : 3.0f, up = car ? 2.2f : 1.2f, h = th * game::kDeg2Rad;
  camtrack::Pose p;
  p.pos = game::vec(tp.x + sinf(h) * back, tp.y - cosf(h) * back, tp.z + up);
  p.pitch = -atanf((up - (car ? 0.6f : 0.4f)) / back) / game::kDeg2Rad;
  p.yaw = th;
  p.s = lookHere();
  p.s.fov = g_CamFOV;
  p.s.roll = g_CamRoll;
  session::setCamera(p);
}

bool stageClip(int index) {
  logfile::doing("placing a clip");
  g_playing = false;
  g_editCam = g_moveLight = false;
  g_loadingName = g_project.clips[size_t(index)].name;
  if (!session::open(g_project, index, progressLoading)) {
    say("That clip couldn't be placed (missing file or models).");
    return false;
  }
  g_t = session::start();
  g_light = 0;
  placeCamera();
  return true;
}

// The next clip in direction dir (+1 / -1) that is staged, or -1.
int nextPlayable(int from, int dir) {
  for (int i = from + dir; i >= 0 && i < int(g_project.clips.size()); i += dir)
    if (session::clipAt(i)) return i;
  return -1;
}

const float kMinClip = 0.1f; // seconds a trim leaves at least

// ---- The project on film ----
film::Warp warpOf(int i) { return film::Warp(g_project.clips[size_t(i)], session::startOf(i), session::endOf(i)); }
double filmLength(int i) { return session::clipAt(i) ? warpOf(i).length() : 0.0; }
// The crossfade from clip i into the next one that can be shown, in seconds of film.
float crossAfter(int i) {
  const float want = g_project.clips[size_t(i)].cross;
  const int next = want > 0.f ? nextPlayable(i, +1) : -1;
  return next < 0 ? 0.f : film::crossLength(want, filmLength(i), filmLength(next));
}
// The fades that show: a crossfade takes their place at its end of the clip.
void fadesOf(int i, float &in, float &out) {
  const int prev = nextPlayable(i, -1);
  in = prev >= 0 && crossAfter(prev) > 0.f ? 0.f : g_project.clips[size_t(i)].fadeIn;
  out = crossAfter(i) > 0.f ? 0.f : g_project.clips[size_t(i)].fadeOut;
}
// Where each clip starts, how long it is, and how much of its end the next one shares.
struct Piece { double at = 0, len = 0; float cross = 0; };
std::vector<Piece> layout(double &total) {
  std::vector<Piece> list(g_project.clips.size());
  for (size_t i = 0; i < list.size(); ++i) list[i].len = filmLength(int(i));
  double at = 0;
  total = 0;
  for (size_t i = 0; i < list.size(); ++i) {
    list[i].at = at;
    if (list[i].len <= 0.0) continue; // couldn't be read
    size_t next = i + 1;
    while (next < list.size() && list[next].len <= 0.0) ++next;
    if (next < list.size()) list[i].cross = film::crossLength(g_project.clips[i].cross, list[i].len, list[next].len);
    total = at + list[i].len;
    at = total - list[i].cross;
  }
  return list;
}

// Move the timeline into another clip of the staged project (instant), at
// its start or end; the camera takes that clip's own camera there.
bool enterClip(int index, bool atStart) {
  keepView();
  g_loadingName = g_project.clips[size_t(index)].name;
  if (!session::open(g_project, index, progressLoading)) return false;
  g_light = 0;
  g_t = atStart ? session::start() : session::end();
  placeCamera();
  return true;
}

// ---- Undo ----------------------------------------------------------------------
// The whole project as it was before a change, with the view and playhead, so
// undoing also shows what changed.
struct Step {
  std::vector<ProjectClip> clips;
  int index = 0;
  float t = 0;
  camtrack::Pose view;
  bool gameCam = false;
  CamMode mode = CamMode::Free;
  int target = -1;
  Transition transition = Transition::Smooth;
};
std::vector<Step> g_undo, g_redo;
std::string g_undoTag; // repeats of the same change (a held arrow key) are one step
double g_undoAt = 0;
size_t g_editStep = 0;             // undo steps when Edit Camera went on

Step stepNow() {
  Step s;
  s.clips = g_project.clips;
  s.index = session::index();
  s.t = g_t;
  session::cameraState(s.view.pos, s.view.pitch, s.view.yaw);
  s.view.s.fov = g_CamFOV;
  s.view.s.roll = g_CamRoll;
  s.gameCam = session::gameCamera();
  s.mode = g_newMode;
  s.target = g_newTarget;
  s.transition = g_newTransition;
  return s;
}

// Call before a change to the project.
void saveUndo(const std::string &tag) {
  double now = game::now();
  bool same = !tag.empty() && tag == g_undoTag && now - g_undoAt < 1.0;
  g_undoTag = tag;
  g_undoAt = now;
  if (same) return;
  g_undo.push_back(stepNow());
  if (g_undo.size() > 100) g_undo.erase(g_undo.begin());
  g_redo.clear();
}

void undo(bool redo) {
  std::vector<Step> &from = redo ? g_redo : g_undo, &to = redo ? g_undo : g_redo;
  if (from.empty()) { say(redo ? "Nothing to redo." : "Nothing to undo.", 1.5f); return; }
  Step s = std::move(from.back());
  from.pop_back();
  to.push_back(stepNow());
  g_undoTag.clear();
  g_playing = false;
  bool same = s.clips.size() == g_project.clips.size();
  for (size_t i = 0; same && i < s.clips.size(); ++i) same = s.clips[i].id == g_project.clips[i].id;
  g_project.clips = std::move(s.clips);
  if (!same) {
    if (!stageClip(s.index)) return;
  } else if (s.index != session::index()) {
    enterClip(s.index, true);
  }
  g_t = s.t;
  g_newMode = g_lastMode = s.mode; // the view below is right already: no jump to the target
  g_newTarget = g_lastTarget = s.target;
  g_newTransition = s.transition;
  g_rollOf = nullptr;
  session::setCamera(s.view);
  session::setGameCamera(s.gameCam);
  session::refreshWorld();
  say(redo ? "Redone." : "Undone.", 1.5f);
}

void setMoveLight(bool on);
void setEditCamera(bool on) {
  if (on == g_editCam) return;
  if (on) {
    setMoveLight(false);
    saveUndo(""); // so undo can bring this view back
    g_editStep = g_undo.size();
    g_playing = false;
    say(padConnected() ? "Editing the camera. B when done."
                       : trf("Editing the camera. {key} or Esc when done.", {{"key", keyOf(Act::EditCamera)}}), 4.f);
  } else {
    Step now = stepNow();
    const camtrack::Pose &a = g_undo.empty() ? now.view : g_undo.back().view, &b = now.view;
    bool still = fabsf(a.pos.x - b.pos.x) + fabsf(a.pos.y - b.pos.y) + fabsf(a.pos.z - b.pos.z) < 1e-3f &&
                 fabsf(a.pitch - b.pitch) + fabsf(a.yaw - b.yaw) + fabsf(a.s.roll - b.s.roll) + fabsf(a.s.fov - b.s.fov) < 1e-2f;
    if (still && !g_undo.empty() && g_undo.size() == g_editStep) g_undo.pop_back(); // never moved: nothing to undo
    if (!still) say("Camera held here. Add a keyframe to keep this view.", 3.f);
  }
  g_editCam = on;
}

const camtrack::LightMark *lightMark(int i) {
  for (const camtrack::LightMark &m : camtrack::lightMarks())
    if (m.index == i) return &m;
  return nullptr;
}

void setMoveLight(bool on) {
  if (on == g_moveLight) return;
  ProjectClip *pc = session::pclip();
  const bool have = pc && g_light >= 0 && g_light < int(pc->lights.size());
  if (on) {
    if (!have) { say("Add a light first, on the Lighting tab."); return; }
    setEditCamera(false);
    saveUndo("");
    g_editStep = g_undo.size();
    g_playing = false;
    say(padConnected() ? "Moving the light. B when done."
                       : trf("Moving the light. {key} or Esc when done.", {{"key", keyOf(Act::MoveLight)}}), 4.f);
  } else if (have && !g_undo.empty() && g_undo.size() == g_editStep) { // never moved: nothing to undo
    const Step &was = g_undo.back();
    if (was.index == session::index() && was.index < int(was.clips.size()) && was.clips[size_t(was.index)].lights.size() == pc->lights.size()) {
      const Light &a = was.clips[size_t(was.index)].lights[size_t(g_light)], &b = pc->lights[size_t(g_light)];
      if (a.pos[0] == b.pos[0] && a.pos[1] == b.pos[1] && a.pos[2] == b.pos[2] && a.aim[0] == b.aim[0] && a.aim[1] == b.aim[1] &&
          a.rotation == b.rotation && a.aimAtTarget == b.aimAtTarget && a.level == b.level && a.on == b.on)
        g_undo.pop_back();
    }
  }
  g_moveLight = on;
  if (g_tab == 2 && g_row > 0) g_row += on ? 1 : -1; // its Speed row comes and goes above the others
}

void openProject(Project p) {
  g_undo.clear();
  g_redo.clear();
  g_undoTag.clear();
  g_project = std::move(p);
  g_tab = 0;
  g_row = 0;
  g_newMode = CamMode::Free; // not the last project's camera mode and target
  g_newTarget = -1;
  g_screen = Screen::Project;
  g_screenAt = vui::time();
  if (g_project.clips.empty() || !stageClip(0)) {
    go(Screen::Main);
  }
}

// Puts clips in after the one being edited and goes to the first of them. A
// recording that is in the project already is there at once; others load.
Settings &settingsHere();
bool insertClips(const std::vector<ProjectClip> &add) {
  const int i = session::index();
  saveUndo("");
  keepView();
  const std::vector<ProjectClip> before = g_project.clips;
  g_project.clips.insert(g_project.clips.begin() + i + 1, add.begin(), add.end());
  if (stageClip(i + 1)) return true;
  g_project.clips = before;
  if (!g_undo.empty()) g_undo.pop_back();
  stageClip(i);
  say("That clip couldn't be placed, so nothing was added.", 4.f);
  return false;
}

// Shows a clip that is staged, at a moment of it, with its own camera.
void resumeAt(int index, float t) {
  if (!stageClip(index)) return;
  g_t = clampf(t, session::first(), session::clip()->duration());
  placeCamera();
}

// Takes the clip at `from` out and puts it back in as number `to`.
void moveClip(int from, int to) {
  const int n = int(g_project.clips.size());
  if (from == to || from < 0 || to < 0 || from >= n || to >= n) return;
  saveUndo("");
  keepView();
  const uint32_t shown = session::pclip()->id;
  auto at = g_project.clips.begin();
  if (from < to) std::rotate(at + from, at + from + 1, at + to + 1);
  else std::rotate(at + to, at + from, at + from + 1);
  int index = 0;
  while (g_project.clips[size_t(index)].id != shown) ++index;
  resumeAt(index, g_t);
}

// Cuts the clip in two at the playhead. Both halves keep every keyframe and
// speed point, so the camera and the speed run through the cut unchanged, and
// either half can be trimmed back out.
void splitHere() {
  const int i = session::index();
  if (g_t < session::start() + kMinClip || g_t > session::end() - kMinClip) {
    say("Move the playhead inside the clip to split it there.");
    return;
  }
  saveUndo("");
  keepView();
  ProjectClip second = g_project.clips[size_t(i)];
  second.id = newClipId();
  second.in = g_t;
  second.fadeIn = 0.f;
  ProjectClip &first = g_project.clips[size_t(i)];
  first.out = g_t;
  first.fadeOut = first.cross = 0.f;
  g_project.clips.insert(g_project.clips.begin() + i + 1, second);
  resumeAt(i + 1, g_t);
  say("Clip split. This is the second part.");
}

// ---- Copy and paste ----
struct Board {
  enum Kind { Empty, Keys, Look } kind = Empty;
  std::vector<Keyframe> keys; // times from the first one
  std::string from;           // the recording they were made on
  Settings look;
} g_board;

void copyKeys(bool all) {
  const ProjectClip *pc = session::pclip();
  if (!pc) return;
  const int here = keyAt(*pc, g_t, 0.04f);
  if (all ? pc->keys.empty() : here < 0) { say(all ? "This clip has no keyframes." : "No keyframe here to copy."); return; }
  g_board = Board{};
  g_board.kind = Board::Keys;
  g_board.from = pc->path;
  if (all) g_board.keys = pc->keys;
  else g_board.keys.push_back(pc->keys[size_t(here)]);
  const float first = g_board.keys.front().t;
  for (Keyframe &k : g_board.keys) k.t -= first;
  say(all && pc->keys.size() > 1 ? trf("{count} keyframes copied.", {{"count", std::to_string(pc->keys.size())}}) : "Keyframe copied.", 1.5f);
}
void pasteKeys() {
  ProjectClip *pc = session::pclip();
  if (!pc) return;
  if (g_board.kind != Board::Keys) { say("No keyframes copied yet."); return; }
  saveUndo("");
  const float dur = session::clip()->duration();
  int in = 0, late = 0;
  bool retargeted = false;
  for (Keyframe k : g_board.keys) {
    k.t += g_t;
    if (k.t > dur + 1e-3f) { ++late; continue; }
    if (k.target >= 0 && g_board.from != pc->path) { // people and cars have other numbers in every recording
      k.target = -1;
      retargeted = retargeted || k.mode != CamMode::Free;
    }
    for (int old; (old = keyAt(*pc, k.t, 0.04f)) >= 0;) pc->keys.erase(pc->keys.begin() + old);
    pc->keys.push_back(k);
    ++in;
  }
  sortKeys(*pc);
  session::setGameCamera(false);
  placeCamera();
  g_rollOf = nullptr;
  std::string m = in == 1 ? tr("Keyframe pasted.", "say") : trf("{count} keyframes pasted.", {{"count", std::to_string(in)}});
  if (late) m += " " + trf("{count} didn't fit before the clip's end.", {{"count", std::to_string(late)}});
  if (retargeted) m += " " + tr("They follow the player here.", "say");
  say(m, late || retargeted ? 4.f : 1.5f);
}

void copyLook() {
  g_board = Board{};
  g_board.kind = Board::Look;
  g_board.look = settingsHere();
  say("Look copied.", 1.5f);
}
void pasteLook(bool everyClip) {
  if (g_board.kind != Board::Look) { say("No look copied yet."); return; }
  saveUndo("");
  for (ProjectClip &c : g_project.clips) {
    if (!everyClip && c.id != session::pclip()->id) continue;
    applyLook(c.look, g_board.look);
    for (Keyframe &k : c.keys) applyLook(k.s, g_board.look);
  }
  say(everyClip ? "Look pasted to every clip." : "Look pasted to this clip.", 1.5f);
}

// ---- Speed ramp ----
// With speed points, the slider sets the one at the playhead, or adds one.
void setSpeedHere(float v) {
  ProjectClip &pc = *session::pclip();
  if (pc.ramp.empty()) { pc.speed = v; return; }
  const int i = film::speedPointAt(pc, g_t);
  if (i >= 0) { pc.ramp[size_t(i)].speed = v; return; }
  pc.ramp.push_back({g_t, v});
  film::sortSpeedPoints(pc);
}
void toggleSpeedPoint() {
  ProjectClip &pc = *session::pclip();
  const int i = film::speedPointAt(pc, g_t);
  if (i < 0) {
    pc.ramp.push_back({g_t, film::speedAt(pc, g_t)});
    film::sortSpeedPoints(pc);
    say(pc.ramp.size() == 1 ? "Speed point added. Move the playhead and change the speed for the next one." : "Speed point added.", 3.f);
    return;
  }
  if (pc.ramp.size() == 1) pc.speed = pc.ramp[0].speed; // the last one: its speed stays
  pc.ramp.erase(pc.ramp.begin() + i);
  say("Speed point removed.", 1.5f);
}

// Add Clips, from inside a project. The scene stays placed behind the menu.
void screenAddClips() {
  if (!session::isOpen()) { go(Screen::Main); return; }
  session::setInput(false);
  session::show(g_t, false, true);
  backdrop();
  header("Add Clips", g_project.name.c_str());
  std::vector<ProjectClip> add;
  if (pickClips("Add to Project", "They go in after the current clip.", add)) {
    g_screen = Screen::Project;
    if (insertClips(add)) say(add.size() == 1 ? "Clip added." : trf("{count} clips added.", {{"count", std::to_string(add.size())}}));
  } else if (back()) {
    g_screen = Screen::Project;
  }
}

// The key under the playhead (edited in place), or null.
Keyframe *keyHere() {
  ProjectClip *pc = session::pclip();
  if (!pc) return nullptr;
  int i = keyAt(*pc, g_t, 0.04f);
  return i >= 0 ? &pc->keys[size_t(i)] : nullptr;
}
// The keyframe at the playhead was changed in the menu: look through it, as playing will.
void showKey(const Keyframe &k) {
  camtrack::Pose p;
  if (!camtrack::resolveKey(k, g_t, p)) return;
  g_rollOf = nullptr;
  session::setCamera(p);
}
// Its place is kept in its mode's own terms (in the world, or from the target), so another
// mode needs it worked out anew: only the mode was changed, and a place in the world became
// an offset of hundreds of metres from the car, seen only once it played.
void setKeyMode(Keyframe &k, CamMode mode) {
  static Keyframe s_made; // Chase has a view of its own: going on past it brings the one before back
  static camtrack::Pose s_view;
  static bool s_have = false;
  const bool same = s_have && s_made.t == k.t && s_made.mode == k.mode && s_made.target == k.target && s_made.s.roll == k.s.roll &&
                    !memcmp(s_made.pos, k.pos, sizeof(k.pos)) && !memcmp(s_made.rot, k.rot, sizeof(k.rot));
  if (!same) s_have = camtrack::resolveKey(k, g_t, s_view);
  k = camtrack::inMode(k, s_view, mode, g_t);
  s_made = k;
  showKey(k);
}
Settings &settingsHere() { // the keyframe's at the playhead, else the clip's own
  if (Keyframe *k = keyHere()) return k->s;
  return lookHere();
}

std::string targetName(int id) { // "Vehicle 3": the word is translated, the number kept
  std::string name = "Player";
  if (id >= 0)
    for (const auto &t : replay::targets())
      if (int(t.id) == id) { name = t.label; break; }
  const size_t gap = name.rfind(' ');
  if (gap == std::string::npos || !isdigit(uint8_t(name[gap + 1]))) return tr(name, "target");
  return tr(name.substr(0, gap), "target") + name.substr(gap);
}
int cycleTarget(int id, int dir) {
  const auto &ts = replay::targets();
  std::vector<int> ids{-1};
  for (const auto &t : ts)
    if (t.kind != EntityKind::Player) ids.push_back(int(t.id));
  int i = 0;
  for (size_t k = 0; k < ids.size(); ++k)
    if (ids[k] == id) i = int(k);
  i = (i + dir + int(ids.size())) % int(ids.size());
  return ids[size_t(i)];
}

std::string pct(float v) {
  char b[16];
  snprintf(b, sizeof(b), "%d%%", int(lroundf(v * 100.f)));
  return b;
}
std::string num(float v, const char *fmt) {
  char b[24];
  snprintf(b, sizeof(b), fmt, v);
  return b;
}

// Trimming. The recording itself is never cut, so either end can be moved back out.
void trimStart(ProjectClip &pc, float t) {
  float last = session::end() - kMinClip;
  pc.in = clampf(t, 0.f, fmaxf(0.f, last));
  if (pc.in <= session::first() + 0.02f) pc.in = 0.f;
}
void trimEnd(ProjectClip &pc, float t) {
  float dur = session::clip()->duration();
  pc.out = fmaxf(t, session::start() + kMinClip);
  if (pc.out >= dur - 0.02f) pc.out = -1.f;
}

// Adds a keyframe at the playhead, or updates the one there, from the camera as it is.
void keyframeHere() {
  ProjectClip *pc = session::pclip();
  if (!pc) return;
  saveUndo("");
  Vector3 cp;
  float p, y;
  session::cameraState(cp, p, y);
  Settings s = settingsHere();
  s.fov = g_CamFOV;
  s.roll = g_CamRoll;
  Keyframe *here = keyHere();
  CamMode mode = here ? here->mode : g_newMode;
  int target = here ? here->target : g_newTarget;
  Keyframe k = camtrack::capture(cp, p, y, s, mode, target, g_t);
  k.transition = here ? here->transition : g_newTransition;
  if (here) *here = k;
  else pc->keys.push_back(k);
  sortKeys(*pc);
  say(here ? "Keyframe updated." : "Keyframe added.", 1.5f);
}
void deleteKeyHere() {
  ProjectClip *pc = session::pclip();
  int i = pc ? keyAt(*pc, g_t, 0.04f) : -1;
  if (i < 0) { say(trf("No keyframe here. {back} / {on}, or a click on one, goes to it.", {{"back", g(Act::ClipStart)}, {"on", g(Act::ClipEnd)}})); return; }
  saveUndo("");
  pc->keys.erase(pc->keys.begin() + i);
  say("Keyframe deleted.", 1.5f);
}

Row sliderRow(const char *label, const char *desc, float *v, float lo, float hi, float step, std::function<std::string()> show) {
  Row r;
  r.label = label;
  r.desc = desc;
  r.value = std::move(show);
  r.slider = [=] { return (*v - lo) / (hi - lo); };
  r.adjust = [=](int d) { *v = clampf(*v + step * float(d), lo, hi); };
  r.set = [=](float k) { *v = clampf(lo + roundf((hi - lo) * k / step) * step, lo, hi); };
  return r;
}
Row toggleRow(const char *label, const char *desc, bool *v) {
  Row r;
  r.label = label;
  r.desc = desc;
  r.value = [=] { return std::string(*v ? "On" : "Off"); };
  r.toggle = [=] { return *v; };
  r.adjust = [=](int) { *v = !*v; };
  r.activate = [=] { *v = !*v; };
  return r;
}

camtrack::Pose viewNow() {
  camtrack::Pose p;
  session::cameraState(p.pos, p.pitch, p.yaw);
  return p;
}

// Where a light is, seen from the camera: lights are easily lost behind it.
std::string lightWhere(int i) {
  for (const camtrack::LightMark &m : camtrack::lightMarks())
    if (m.index == i) {
      const camtrack::Pose c = viewNow();
      const float dx = m.pos.x - c.pos.x, dy = m.pos.y - c.pos.y, dz = m.pos.z - c.pos.z;
      float sx = 0, sy = 0;
      return " " + trf(game::worldToScreen(m.pos, &sx, &sy) ? "It is {distance} from the camera." : "It is {distance} from the camera, out of view.",
                       {{"distance", num(sqrtf(dx * dx + dy * dy + dz * dz), "%.1f m")}});
    }
  return "";
}

std::vector<Row> rowsFor(int tab) {
  std::vector<Row> rows;
  ProjectClip *pc = session::pclip();
  Settings &s = settingsHere();
  switch (tab) {
  case 0: { // CAMERA
    {
      Row r;
      r.label = "Edit Camera";
      r.desc = trf("On: move the camera, with the controls shown along the bottom. Off: the mouse is a pointer. ({key})", {{"key", keyOf(Act::EditCamera)}});
      r.value = [] { return std::string(g_editCam ? "On" : "Off"); };
      r.toggle = [] { return g_editCam; };
      r.adjust = [](int) { setEditCamera(!g_editCam); };
      r.activate = [] { setEditCamera(!g_editCam); };
      r.noUndo = true;
      rows.push_back(r);
    }
    rows.push_back(sliderRow("Speed", "The movement speed of the camera.", &g_CamSpeed, 0.01f, 2.f, 0.01f,
                          [] { return pct(g_CamSpeed); }));
    rows.back().noUndo = true;
    size_t cameraRows = rows.size(); // the keyframe rows below go here, above the lens
    rows.push_back(sliderRow("Field of View", "How wide the lens is. Lower values zoom in.", &s.fov, 5.f, 120.f, 0.5f,
                          [&s] { return num(s.fov, "%.1f\xC2\xB0"); }));
    rows.push_back(sliderRow("Roll", "Tilt the camera sideways.", &s.roll, -180.f, 180.f, 1.f,
                          [&s] { return num(s.roll, "%.0f\xC2\xB0"); }));
    rows.push_back(toggleRow("Depth of Field", "Blur what is in front of and behind the focus distance.", &s.dof));
    rows.push_back(sliderRow("Focus Distance", "How far from the camera things are sharp.", &s.focusDistance, 0.3f, 300.f,
                          0.25f, [&s] { return num(s.focusDistance, "%.1f m"); }));
    rows.push_back(toggleRow("Focus on Target", "Keep the focus distance on the camera's target while it moves.", &g_autoFocus));
    rows.back().noUndo = true;
    rows.push_back(sliderRow("Aperture", "Lower values give a shallower, blurrier depth of field.", &s.aperture, 0.f, 1.f,
                          0.02f, [&s] { return num(lens::fNumber(s.aperture), "f/%.1f"); }));
    if (s.dof) { // the game's own sums, as in its Focus Guide
      const lens::Range in = lens::sharp(lens::focalLength(s.fov), lens::fNumber(s.aperture), s.focusDistance);
      rows.back().desc = trf(in.far_ < 0.f ? "Lower values blur more. Sharp now from {near} on." : "Lower values blur more. Sharp now from {near} to {far}.",
                             {{"near", num(in.near_, "%.1f m")}, {"far", num(in.far_, "%.1f m")}});
    }
    rows.push_back(toggleRow("Focus Guide", "Show what is in and out of focus. Needs Depth of Field; never in an export.", &g_focusGuide));
    rows.back().noUndo = true;
    rows.push_back(sliderRow("Shutter Speed", "Slower shutter speeds add motion blur.", &s.shutter, 0.f, 1.f, 0.02f,
                          [&s] { return s.shutter <= 0.001f ? std::string("1/1000") : num(1.f / (1000.f - 970.f * s.shutter), "1/%.0f"); }));
    rows.back().value = [&s] {
      int den = int(1000.f - 970.f * s.shutter);
      return "1/" + std::to_string(den < 30 ? 30 : den);
    };
    rows.push_back(toggleRow("Preview Motion Blur", "Show motion blur while the clip plays here. Exports use Shutter Speed and Motion Blur Samples.", &g_blurPreview));
    rows.back().noUndo = true;
    rows.push_back(sliderRow("Camera Shake", "Handheld movement. Held steady while you edit the camera.", &s.shake, 0.f, 1.f, 0.02f, [&s] { return pct(s.shake); }));
    {
      Row r;
      r.label = "Aspect Ratio";
      r.desc = "The frame shown in the preview. Bars are a guide; export keeps the full frame.";
      r.value = [&s] { return std::string(framing::frameOf(s.aspect).name); };
      r.adjust = [&s](int d) { s.aspect = framing::step(s.aspect, d); };
      rows.push_back(r);
    }
    rows.push_back(toggleRow("Grid", "Show a rule-of-thirds grid.", &s.grid));
    {
      Row r;
      r.label = "Camera Mode";
      switch (keyHere() ? keyHere()->mode : g_newMode) { // all five at once didn't fit
      case CamMode::LookAt: r.desc = "Look At: stays in place and keeps the target in view."; break;
      case CamMode::Follow: r.desc = "Follow: moves and turns with the target, but stays level."; break;
      case CamMode::Chase: r.desc = "Chase: stays behind the target, aimed at it."; break;
      case CamMode::Mounted: r.desc = "Mounted: fixed to the target, tilting and rolling with it."; break;
      default: r.desc = "Free: stays where you put it."; break;
      }
      r.value = [] { return std::string(camModeName(keyHere() ? keyHere()->mode : g_newMode)); };
      r.adjust = [](int d) {
        Keyframe *k = keyHere();
        const CamMode to = CamMode((int(k ? k->mode : g_newMode) + d + int(CamMode::Count)) % int(CamMode::Count));
        if (k) setKeyMode(*k, to);
        else g_newMode = to;
      };
      rows.push_back(r);
    }
    {
      Row r;
      r.label = "Target";
      r.desc = "What the camera tracks: the player, or any recorded vehicle or person.";
      r.value = [] { return std::string(targetName(keyHere() ? keyHere()->target : g_newTarget)); };
      r.adjust = [](int d) {
        int &t = keyHere() ? keyHere()->target : g_newTarget;
        t = cycleTarget(t, d);
        if (keyHere() && keyHere()->mode != CamMode::Free) showKey(*keyHere());
      };
      rows.push_back(r);
    }
    {
      Row r;
      r.label = "Transition";
      r.desc = "How the camera moves from this keyframe to the next one.";
      r.value = [] { return std::string(transitionName(keyHere() ? keyHere()->transition : g_newTransition)); };
      r.adjust = [](int d) {
        Transition &t = keyHere() ? keyHere()->transition : g_newTransition;
        t = Transition((int(t) + d + int(Transition::Count)) % int(Transition::Count));
      };
      rows.push_back(r);
    }
    {
      Row r;
      r.label = keyHere() ? "Update Keyframe" : "Add Keyframe";
      r.desc = trf("Keep this view at the playhead ({key}). The camera moves from one keyframe to the next.", {{"key", g(Act::AddKeyframe)}});
      r.activate = keyframeHere;
      r.noUndo = true; // saves its own
      rows.push_back(r);
      r.label = "Delete Keyframe";
      r.desc = trf("Remove the keyframe at the playhead ({key}). {previous} / {next} go to the previous and next one.",
                   {{"key", g(Act::DeleteKeyframe)}, {"previous", keyOf(Act::PrevKeyframe)}, {"next", keyOf(Act::NextKeyframe)}});
      r.value = [pc] {
        int i = pc ? keyAt(*pc, g_t, 0.04f) : -1;
        int all = pc ? int(pc->keys.size()) : 0;
        return i < 0 ? std::string(all ? "None Here" : "None") : std::to_string(i + 1) + " / " + std::to_string(all);
      };
      r.activate = deleteKeyHere;
      rows.push_back(r);
    }
    // Mode, target, transition and the keyframe rows first, then the lens.
    std::rotate(rows.begin() + std::ptrdiff_t(cameraRows), rows.end() - 5, rows.end());
    {
      Row r;
      r.noUndo = true; // each saves its own
      r.label = "Copy Keyframe";
      r.desc = trf("Copy the keyframe at the playhead, camera and look ({key}).", {{"key", keyOf(Act::Copy)}});
      r.activate = [] { copyKeys(false); };
      rows.push_back(r);
      r.label = "Copy All Keyframes";
      r.desc = "Copy the whole camera move, to use it again here or on another clip.";
      r.activate = [] { copyKeys(true); };
      rows.push_back(r);
      r.label = "Paste Keyframes";
      r.desc = trf("Put them in from the playhead on ({key}). Free ones keep their place in the world.", {{"key", keyOf(Act::Paste)}});
      r.value = [] { return g_board.kind == Board::Keys ? std::to_string(g_board.keys.size()) : std::string("None Copied"); };
      r.activate = pasteKeys;
      rows.push_back(r);
    }
    break;
  }
  case 1: { // EFFECTS
    {
      Row r;
      r.label = "Filter";
      r.desc = "A Photo Studio filter.";
      r.value = [&s] { return std::string(effects::filterName(s.filter)); };
      r.count = [&s] { return std::make_pair(s.filter + 1, effects::filterCount()); };
      r.adjust = [&s](int d) { s.filter = (s.filter + d + effects::filterCount()) % effects::filterCount(); };
      rows.push_back(r);
    }
    rows.push_back(sliderRow("Filter Intensity", "How strong the filter is.", &s.filterIntensity, 0.f, 1.f, 0.02f,
                          [&s] { return pct(s.filterIntensity); }));
    struct S { const char *l, *d; float *v; float lo, hi; };
    S list[] = {{"Exposure", "Brighten or darken the image.", &s.exposure, -1, 1},
                {"Contrast", "The difference between light and dark.", &s.contrast, -1, 1},
                {"Saturation", "Colour intensity.", &s.saturation, -1, 1},
                {"Gamma", "Brightness of the mid-tones.", &s.gamma, -1, 1},
                {"Shadows", "Lift or crush the dark areas.", &s.shadows, -1, 1},
                {"Highlights", "Lift or pull down the bright areas.", &s.highlights, -1, 1},
                {"Temperature", "Cooler (blue) or warmer (orange).", &s.temperature, -1, 1},
                {"Tint", "Green or magenta.", &s.tint, -1, 1},
                {"Vignette", "Darken the corners.", &s.vignette, 0, 1},
                {"Grain", "Film grain.", &s.grain, 0, 1},
                {"Bloom", "Glow around bright light.", &s.bloom, 0, 1},
                {"Lens Flare", "Flares from bright lights.", &s.lensFlare, 0, 1},
                {"Chromatic Aberration", "Colour fringes towards the edges.", &s.chromatic, 0, 1}};
    for (const S &e : list) {
      float *v = e.v;
      float lo = e.lo;
      rows.push_back(sliderRow(e.l, e.d, v, e.lo, e.hi, 0.02f, [v, lo] {
        int p = int(lroundf(*v * 100.f));
        return lo < 0 ? (p > 0 ? "+" : "") + std::to_string(p) : std::to_string(p);
      }));
    }
    rows.push_back(toggleRow("Mirror", "Flip the image horizontally.", &s.mirror));
    {
      Row r;
      r.noUndo = true;
      r.label = "Copy Look";
      r.desc = "Copy the effects here, with the depth of field, shutter and shake. Not the view, focus distance or weather.";
      r.activate = copyLook;
      rows.push_back(r);
      r.label = "Paste Look";
      r.desc = "Give this clip, and all its keyframes, the look you copied.";
      r.value = [] { return std::string(g_board.kind == Board::Look ? "" : "None Copied"); };
      r.activate = [] { pasteLook(false); };
      rows.push_back(r);
      r.label = "Paste Look to All Clips";
      r.desc = "Give every clip of the project the look you copied.";
      r.activate = [] { pasteLook(true); };
      rows.push_back(r);
    }
    break;
  }
  case 2: { // LIGHTING: Photo Studio's Lighting rows (docs/camera-replay/photo-studio-lights.md section 5)
    if (!pc) break;
    const int presets = camtrack::lightPresets();
    if (presets <= 0) {
      Row r;
      r.label = "Lights";
      r.desc = presets < 0 ? "Lights can't be used with this version of the game or VISE. The log file says why." : "The game's light system is loading.";
      r.value = [presets] { return std::string(presets < 0 ? "Not Available" : "Loading"); };
      rows.push_back(r);
      break;
    }
    if (!pc->lights.empty()) { // first, so A on a controller turns it on and off
      Row r;
      r.label = "Move Light";
      r.desc = trf("On: move the light, with the camera's controls. The camera stays where it is. ({key})", {{"key", keyOf(Act::MoveLight)}});
      r.value = [] { return std::string(g_moveLight ? "On" : "Off"); };
      r.toggle = [] { return g_moveLight; };
      r.adjust = [](int) { setMoveLight(!g_moveLight); };
      r.activate = [] { setMoveLight(!g_moveLight); };
      r.noUndo = true;
      rows.push_back(r);
      if (g_moveLight) {
        rows.push_back(sliderRow("Speed", "The movement speed of the camera.", &g_CamSpeed, 0.01f, 2.f, 0.01f, [] { return pct(g_CamSpeed); }));
        rows.back().noUndo = true;
      }
    }
    if (pc->lights.size() < 5) {
      Row r;
      r.label = "Add Light";
      r.desc = "Place a new light. Up to 5, as in Photo Studio.";
      r.activate = [pc] {
        if (pc->lights.size() >= 5) return;
        Light l;
        l.target = g_newTarget;
        l.preset = 0;      // Stage Light
        l.level = 50;
        camtrack::placeLight(l, g_t, viewNow());
        pc->lights.push_back(l);
        g_light = int(pc->lights.size()) - 1;
      };
      rows.push_back(r);
    }
    if (pc->lights.empty()) break;
    g_light = std::min(std::max(g_light, 0), int(pc->lights.size()) - 1);
    Light &l = pc->lights[size_t(g_light)];
    const size_t li = size_t(g_light);
    // What the light has now: the override, else what the preset gave the live game light.
    auto live = [li](float (*get)(int), float fallback) {
      int id = camtrack::gameLight(li);
      return id >= 0 ? get(id) : fallback;
    };
    const camtrack::PresetInfo *info = camtrack::presetInfo(l.preset);
    const int type = l.type >= 0 ? l.type : (info ? info->type : 1);
    auto overrideRow = [](const char *label, const char *desc, float *v, float lo, float hi, float step,
                          std::function<float()> now, const char *fmt) {
      Row r;
      r.label = label;
      r.desc = desc;
      r.value = [=] { return num(*v >= 0 ? *v : now(), fmt); };
      r.slider = [=] { return ((*v >= 0 ? *v : now()) - lo) / (hi - lo); };
      r.adjust = [=](int d) { *v = clampf((*v >= 0 ? *v : now()) + step * float(d), lo, hi); };
      r.set = [=](float k) { *v = clampf(lo + roundf((hi - lo) * k / step) * step, lo, hi); };
      return r;
    };
    {
      Row r;
      r.label = "Light";
      r.desc = tr("Which light to edit.", "desc") + lightWhere(g_light);
      r.value = [pc] { return std::to_string(g_light + 1) + " / " + std::to_string(pc->lights.size()); };
      r.adjust = [pc](int d) { g_light = (g_light + d + int(pc->lights.size())) % int(pc->lights.size()); };
      rows.push_back(r);
    }
    {
      Row r;
      r.label = "Preset";
      r.desc = "The game's light presets: each has its own shape, spread and colour.";
      r.value = [&l] {
        const camtrack::PresetInfo *pi = camtrack::presetInfo(l.preset);
        return pi ? std::string(pi->name) : trf("Preset {number}", {{"number", std::to_string(l.preset + 1)}});
      };
      r.count = [&l, presets] { return std::make_pair(l.preset + 1, presets); };
      r.adjust = [&l, presets](int d) {
        l.preset = (l.preset + d + presets) % presets;
        // A preset change re-copies type, colour, shadows, falloff, cone and area, as in the game.
        l.type = l.shadowMode = -1;
        l.inner = l.outer = l.areaW = l.areaH = l.rectH = l.rectV = -1.f;
        l.softness = -1.f;
        l.customColour = false;
      };
      rows.push_back(r);
    }
    rows.push_back(toggleRow("Visibility", "Turn this light on or off.", &l.on));
    rows.push_back(sliderRow("Rotation", "The rotation of the light.", &l.rotation, 0.f, 180.f, 1.f,
                             [&l] { return num(l.rotation - 90.f, "%.0f\xC2\xB0"); }));
    {
      Row r;
      r.label = "Type";
      r.desc = "Point, spot, area or rectangle.";
      static const char *names[] = {"Point", "Spot", "Area", "Rectangle"};
      r.value = [type] { return std::string(names[type & 3]); };
      r.adjust = [&l, type](int d) {
        l.type = (type + d + 4) % 4;
        // The game's defaults for the new type (func_0F88D9).
        if (l.type == 1) { l.inner = 30.f; l.outer = 60.f; }
        if (l.type == 2) { l.areaW = l.areaH = 0.1f; }
        if (l.type == 3) { l.areaW = l.areaH = 1.0f; l.rectH = 90.f; l.rectV = 0.f; }
      };
      rows.push_back(r);
    }
    {
      Row r;
      r.label = "Shadows";
      r.desc = "Off, moving shadows, or static shadows.";
      static const char *names[] = {"Off", "Moving", "Static"};
      r.value = [&l] { return l.shadowMode < 0 ? std::string("Preset") : std::string(names[l.shadowMode % 3]); };
      r.adjust = [&l](int d) { l.shadowMode = ((l.shadowMode < 0 ? 2 : l.shadowMode) + d + 3) % 3; };
      rows.push_back(r);
    }
    if (type == 1) {
      float defIn = info ? info->inner : 30.f, defOut = info ? info->outer : 60.f;
      rows.push_back(overrideRow("Inner Angle", "The range of the inner light.", &l.inner, 0.f, 90.f, 1.f,
                                 [=] { return live(nat::spotInnerGet, defIn * game::kDeg2Rad) / game::kDeg2Rad; }, "%.0f\xC2\xB0"));
      rows.back().adjust = [&l, live, defIn, defOut](int d) { // inner stays at or below outer
        float in = l.inner >= 0 ? l.inner : live(nat::spotInnerGet, defIn * game::kDeg2Rad) / game::kDeg2Rad;
        float out = l.outer >= 0 ? l.outer : live(nat::spotOuterGet, defOut * game::kDeg2Rad) / game::kDeg2Rad;
        l.inner = clampf(in + float(d), 0.f, std::min(90.f, out));
      };
      rows.back().set = nullptr; // held against the other angle: steps only
      rows.push_back(overrideRow("Outer Angle", "The range of the outer light.", &l.outer, 0.f, 90.f, 1.f,
                                 [=] { return live(nat::spotOuterGet, defOut * game::kDeg2Rad) / game::kDeg2Rad; }, "%.0f\xC2\xB0"));
      rows.back().adjust = [&l, live, defIn, defOut](int d) { // outer stays at or above inner
        float in = l.inner >= 0 ? l.inner : live(nat::spotInnerGet, defIn * game::kDeg2Rad) / game::kDeg2Rad;
        float out = l.outer >= 0 ? l.outer : live(nat::spotOuterGet, defOut * game::kDeg2Rad) / game::kDeg2Rad;
        l.outer = clampf(out + float(d), std::max(0.f, in), 90.f);
      };
      rows.back().set = nullptr;
    }
    if (type >= 2) {
      float defW = info ? info->areaW : 0.75f, defH = info ? info->areaH : 0.75f;
      auto nowW = [=] { return live(nat::lightAreaWidth, defW); };
      auto nowH = [=] { return live(nat::lightAreaHeight, defH); };
      {
        Row r;
        r.label = "Area Size";
        r.desc = "The size of the light's surface.";
        r.value = [&l, nowH] { return num((l.areaH >= 0 ? l.areaH : nowH()) * 100.f, "%.0f cm"); };
        r.slider = [&l, nowH] { return (l.areaH >= 0 ? l.areaH : nowH()) / 2.f; };
        r.adjust = [&l, nowH](int d) { l.areaW = l.areaH = clampf((l.areaH >= 0 ? l.areaH : nowH()) + 0.01f * float(d), 0.f, 2.f); };
        r.set = [&l](float k) { l.areaW = l.areaH = 2.f * k; };
        rows.push_back(r);
      }
      if (type == 3) {
        rows.push_back(overrideRow("Horizontal Angle", "How far the light spreads sideways.", &l.rectH, 0.f, 90.f, 1.f,
                                   [=] { return live(nat::rectHorizontalGet, 90.f * game::kDeg2Rad) / game::kDeg2Rad; }, "%.0f\xC2\xB0"));
        rows.push_back(overrideRow("Vertical Angle", "How far the light spreads up and down.", &l.rectV, 0.f, 90.f, 1.f,
                                   [=] { return live(nat::rectVerticalGet, 90.f * game::kDeg2Rad) / game::kDeg2Rad; }, "%.0f\xC2\xB0"));
      }
      rows.push_back(overrideRow("Width", "The width of the light's surface (m).", &l.areaW, 0.f, 2.f, 0.01f, nowW, "%.2f m"));
      rows.push_back(overrideRow("Height", "The height of the light's surface (m).", &l.areaH, 0.f, 2.f, 0.01f, nowH, "%.2f m"));
    }
    {
      Row r;
      r.label = "Intensity";
      r.desc = "The intensity of light color.";
      r.value = [&l] { return std::to_string(l.level); };
      r.slider = [&l] { return float(l.level) / 100.f; };
      r.adjust = [&l](int d) { l.level = std::min(100, std::max(0, l.level + d)); };
      r.set = [&l](float k) { l.level = int(k * 100.f + 0.5f); };
      rows.push_back(r);
    }
    {
      float defF = info ? info->falloff : 8.f;
      rows.push_back(overrideRow("Falloff", "The distance covered by the light.", &l.softness, 0.f, 50.f, 0.5f,
                                 [=] { return live(nat::lightFalloffGet, defF); }, "%.1f m"));
    }
    // Colour: hue, saturation and brightness, starting from the preset's colour.
    {
      auto seed = [&l, li] {
        if (l.customColour) return;
        int id = camtrack::gameLight(li);
        if (id >= 0) {
          Vector3 c = nat::lightColourGet(id);
          float r = c.x, g = c.y, b = c.z, mx = std::max(r, std::max(g, b)), mn = std::min(r, std::min(g, b)), h = 0;
          if (mx > mn) {
            if (mx == r) h = 60.f * fmodf((g - b) / (mx - mn), 6.f);
            else if (mx == g) h = 60.f * ((b - r) / (mx - mn) + 2.f);
            else h = 60.f * ((r - g) / (mx - mn) + 4.f);
          }
          l.hsv[0] = h < 0 ? h + 360.f : h;
          l.hsv[1] = mx > 0 ? (mx - mn) / mx * 100.f : 0.f;
          l.hsv[2] = mx * 100.f;
        }
        l.customColour = true;
      };
      auto toRgb = [&l] {
        float h = fmodf(l.hsv[0], 360.f) / 60.f, sat = l.hsv[1] / 100.f, v = l.hsv[2] / 100.f;
        float c = v * sat, x = c * (1.f - fabsf(fmodf(h, 2.f) - 1.f)), m = v - c, r = 0, g = 0, b = 0;
        int seg = int(h) % 6;
        if (seg == 0) { r = c; g = x; } else if (seg == 1) { r = x; g = c; } else if (seg == 2) { g = c; b = x; }
        else if (seg == 3) { g = x; b = c; } else if (seg == 4) { r = x; b = c; } else { r = c; b = x; }
        l.rgb[0] = uint8_t((r + m) * 255.f + 0.5f);
        l.rgb[1] = uint8_t((g + m) * 255.f + 0.5f);
        l.rgb[2] = uint8_t((b + m) * 255.f + 0.5f);
      };
      struct Ch { const char *label, *desc; int i; float hi, step; const char *fmt; };
      static const Ch chans[] = {{"Hue", "The colour of the light.", 0, 360.f, 5.f, "%.0f\xC2\xB0"},
                                 {"Saturation", "How strong the colour is.", 1, 100.f, 2.f, "%.0f"},
                                 {"Brightness", "How bright the colour is.", 2, 100.f, 2.f, "%.0f"}};
      for (const Ch &ch : chans) {
        Row r;
        r.label = ch.label;
        r.desc = ch.desc;
        r.value = [&l, ch] { return l.customColour ? num(l.hsv[ch.i], ch.fmt) : std::string("Preset"); };
        r.slider = [&l, ch] { return l.hsv[ch.i] / ch.hi; };
        r.adjust = [&l, ch, seed, toRgb](int d) {
          seed();
          float v = l.hsv[ch.i] + ch.step * float(d);
          l.hsv[ch.i] = ch.i == 0 ? fmodf(v + 360.f, 360.f) : clampf(v, 0.f, ch.hi);
          toRgb();
        };
        r.set = [&l, ch, seed, toRgb](float k) {
          seed();
          l.hsv[ch.i] = ch.hi * k;
          toRgb();
        };
        rows.push_back(r);
      }
      Row r;
      r.label = "Preset Colour";
      r.desc = "Go back to the colour the preset comes with.";
      r.value = [&l] { return std::string(l.customColour ? "Custom" : "On"); };
      r.activate = [&l] { l.customColour = false; };
      rows.push_back(r);
    }
    // ViceEditor's own placement rows: lights follow the clip, so they need a mode and a target.
    {
      Row r;
      r.label = "Mode";
      r.desc = "Fixed: stays in the world. Track Target: moves with the target. Camera: moves with the camera.";
      r.value = [&l] { return std::string(lightModeName(l.mode)); };
      r.adjust = [&l](int d) {
        const LightMode to = LightMode((int(l.mode) + d + int(LightMode::Count)) % int(LightMode::Count));
        if (const camtrack::LightMark *m = lightMark(g_light)) camtrack::setLightMode(l, to, *m, g_t, viewNow());
        else l.mode = to;
      };
      rows.push_back(r);
    }
    {
      Row r;
      r.label = "Target";
      r.desc = "What a tracking light follows.";
      r.value = [&l] { return std::string(targetName(l.target)); };
      r.adjust = [&l](int d) { l.target = cycleTarget(l.target, d); };
      rows.push_back(r);
    }
    rows.push_back(toggleRow("Aim at Target", "Keep the light pointed at its target. Off: it keeps the direction you give it.", &l.aimAtTarget));
    {
      Row r;
      r.label = "Snap to Camera";
      r.desc = "Move the light to where the camera is.";
      r.activate = [&l] {
        const camtrack::Pose c = viewNow();
        camtrack::moveLight(l, c.pos, g_t, c);
        camtrack::pointLight(l, c.pitch, c.yaw, g_t, c); // it faces where the camera looks
      };
      rows.push_back(r);
    }
    {
      Row r;
      r.label = "Delete Light";
      r.desc = "Remove this light.";
      r.activate = [pc] {
        pc->lights.erase(pc->lights.begin() + g_light);
        g_light = std::max(0, g_light - 1);
      };
      rows.push_back(r);
    }
    break;
  }
  case 3: { // CLIP
    if (!pc) break;
    rows.push_back(toggleRow("Hide Player", "Leave your character out of the shot (J).", &g_hidePlayer));
    rows.back().noUndo = true;
    if (session::hasGameCamera()) {
      Row r;
      r.label = "Game Camera";
      r.desc = "Watch through the camera you played with (G). Flying the camera or adding a keyframe takes over.";
      r.value = [] { return std::string(session::gameCamera() ? "On" : "Off"); };
      r.toggle = [] { return session::gameCamera(); };
      r.adjust = [](int) { session::setGameCamera(!session::gameCamera()); };
      r.activate = [] { session::setGameCamera(!session::gameCamera()); };
      r.noUndo = true;
      rows.push_back(r);
    }
    {
      Row r;
      r.label = "Clip";
      r.desc = "The clip you are editing. Change it to work on another clip of the project.";
      r.value = [] { return std::to_string(session::index() + 1) + " / " + std::to_string(g_project.clips.size()); };
      r.adjust = [](int d) {
        int n = int(g_project.clips.size());
        int to = (session::index() + d + n) % n;
        if (to == session::index()) return;
        keepView();
        stageClip(to);
      };
      r.noUndo = true;
      rows.push_back(r);
    }
    {
      Row r;
      r.label = "Add Clips...";
      r.desc = "Put more recordings in after this clip. The same one can be used as often as you like.";
      r.activate = [] {
        g_playing = false;
        sound::stop();
        refreshClips();
        go(Screen::AddClips);
      };
      r.noUndo = true;
      rows.push_back(r);
      r.label = "Duplicate Clip";
      r.desc = "Put a copy after this clip, with its trim, keyframes and look. Change either without touching the other.";
      r.activate = [] {
        keepView(); // the copy opens with the same camera
        ProjectClip copy = *session::pclip();
        copy.id = newClipId();
        if (insertClips({copy})) say("Clip duplicated. This is the copy.");
      };
      rows.push_back(r);
    }
    {
      Row r;
      r.label = "Split Here";
      r.desc = trf("Cut the clip in two at the playhead ({key}). The camera and speed carry on through the cut.", {{"key", keyOf(Act::Split)}});
      r.activate = splitHere;
      r.noUndo = true;
      rows.push_back(r);
    }
    {
      Row r;
      r.label = "Set Start Here";
      r.desc = "Trim the clip so it starts at the playhead. Or drag the handles on the timeline.";
      r.value = [pc] { return fmtTime(pc->in); };
      r.activate = [pc] {
        if (g_t >= session::end() - kMinClip) pc->out = -1.f; // past the old end: that goes back out
        trimStart(*pc, g_t);
      };
      rows.push_back(r);
    }
    {
      Row r;
      r.label = "Set End Here";
      r.desc = "Trim the clip so it ends at the playhead. Or drag the handles on the timeline.";
      r.value = [pc] { return pc->out > 0 ? fmtTime(pc->out) : std::string("End"); };
      r.activate = [pc] {
        if (g_t <= session::start() + kMinClip) pc->in = 0.f;
        trimEnd(*pc, g_t);
      };
      rows.push_back(r);
      r.label = "Reset Trim";
      r.desc = "Use the whole recording again.";
      r.value = nullptr;
      r.activate = [pc] {
        pc->in = 0.f;
        pc->out = -1.f;
      };
      rows.push_back(r);
    }
    {
      Row r;
      r.label = "Playback Speed";
      r.desc = pc->ramp.empty() ? "Slow motion below 100%." : "The speed at the playhead. Changing it between speed points adds one there.";
      r.value = [pc] { return pct(film::speedAt(*pc, g_t)); };
      r.slider = [pc] { return (film::speedAt(*pc, g_t) - film::kSlowest) / (film::kFastest - film::kSlowest); };
      r.adjust = [pc](int d) { setSpeedHere(film::legal(roundf(film::speedAt(*pc, g_t) * 20.f + float(d)) / 20.f)); };
      r.set = [](float k) { setSpeedHere(film::legal(roundf((film::kSlowest + k * (film::kFastest - film::kSlowest)) * 20.f) / 20.f)); };
      rows.push_back(r);
    }
    {
      Row r;
      const bool here = film::speedPointAt(*pc, g_t) >= 0;
      r.label = here ? "Remove Speed Point" : "Add Speed Point";
      r.desc = "Speed ramps: the speed eases from each point to the next. Yellow marks along the bottom of the timeline.";
      r.value = [pc] { return pc->ramp.empty() ? std::string("None") : std::to_string(pc->ramp.size()); };
      r.activate = toggleSpeedPoint;
      rows.push_back(r);
      if (!pc->ramp.empty()) {
        r.label = "Remove Speed Ramp";
        r.desc = "Play the whole clip at one speed again.";
        r.value = nullptr;
        r.activate = [pc] { pc->ramp.clear(); };
        rows.push_back(r);
      }
    }
    {
      auto fadeRow = [&rows](const char *label, const char *desc, float *v, float most) {
        rows.push_back(sliderRow(label, desc, v, 0.f, most, 0.25f, [v] { return *v <= 0.f ? std::string("Off") : num(*v, "%.2f s"); }));
      };
      fadeRow("Fade In", "Start from black. The sound comes up with the picture.", &pc->fadeIn, 5.f);
      fadeRow("Fade Out", "End in black. The sound goes down with the picture.", &pc->fadeOut, 5.f);
      if (nextPlayable(session::index(), +1) >= 0)
        fadeRow("Crossfade to Next", "Blend into the next clip, instead of the fades there. Here the end holds still; exports blend both moving.",
                &pc->cross, 3.f);
    }
    if (sound::has(pc->path)) {
      rows.push_back(sliderRow("Sound Volume", "The game's sound, recorded with the clip. It plays here and in exports.", &pc->volume,
                               0.f, 1.f, 0.05f, [pc] { return pct(pc->volume); }));
    } else {
      Row r;
      r.label = "Sound Volume";
      r.desc = "This clip was recorded without sound.";
      r.value = [] { return std::string("None"); };
      r.noUndo = true;
      rows.push_back(r);
    }
    {
      const uint32_t recorded = noteOf(pc->path).station;
      Row r;
      r.label = "Radio";
      r.desc = "A station from the game, for this clip only. It adds to the clip's sound: a radio heard while recording stays in it.";
      r.value = [pc, recorded] {
        if (pc->radio < 0) return recorded ? trf("As Recorded: {station}", {{"station", radio::nameOf(recorded)}}) : std::string("None Recorded");
        return pc->radio ? radio::nameOf(uint32_t(pc->radio)) : std::string("Off");
      };
      r.adjust = [pc](int d) {
        const auto &all = radio::stations();
        int at = pc->radio < 0 ? 0 : 1; // as recorded, off, then the stations
        for (size_t i = 0; pc->radio > 0 && i < all.size(); ++i)
          if (int64_t(all[i].id) == pc->radio) at = int(i) + 2;
        const int n = int(all.size()) + 2;
        at = ((at + d) % n + n) % n;
        pc->radio = at == 0 ? -1 : at == 1 ? 0 : int64_t(all[size_t(at - 2)].id);
      };
      rows.push_back(r);
      if (stationFor(*pc)) {
        const bool ready = radioReady(*pc);
        r = Row();
        r.label = ready ? "Get Radio Again" : "Get Radio";
        r.desc = "The game plays the station while the clip's length goes by, and keeps it. An export does this by itself where it's missing.";
        r.value = [ready] { return std::string(ready ? "Ready" : "Not Yet"); };
        r.activate = [] { g_getRadio = true; };
        r.noUndo = true;
        rows.push_back(r);
        rows.push_back(sliderRow("Radio Volume", "How loud the radio is in this clip.", &pc->radioVolume, 0.f, 1.f, 0.05f,
                                 [pc] { return pct(pc->radioVolume); }));
      }
    }
    rows.push_back(toggleRow("Clear Traffic and People", "Keep ambient traffic and passers-by out of the shot.", &pc->hideAmbient));
    {
      Row r;
      r.label = "Time of Day";
      r.desc = "As recorded, or a fixed hour.";
      r.value = [pc] { return pc->hour < 0 ? std::string("As Recorded") : num(float(pc->hour), "%02.0f:00"); };
      r.adjust = [pc](int d) {
        pc->hour = pc->hour + d;
        if (pc->hour > 23) pc->hour = -1;
        if (pc->hour < -1) pc->hour = 23;
        pc->minute = 0;
        session::refreshWorld();
      };
      rows.push_back(r);
    }
    {
      Row r;
      r.label = "Weather";
      r.desc = "As recorded, or one weather for the whole clip.";
      auto current = [pc] {
        if (pc->weather >= 0)
          for (int i = 0; i < world::weatherCount(); ++i)
            if (world::weatherHash(i) == uint32_t(pc->weather)) return i;
        return -1;
      };
      r.value = [current] {
        int i = current();
        return i < 0 ? std::string("As Recorded") : std::string(world::weatherLabel(i));
      };
      r.adjust = [pc, current](int d) {
        int n = world::weatherCount() + 1; // and "As Recorded"
        int i = (current() + 1 + d + n) % n - 1;
        pc->weather = i < 0 ? -1 : int64_t(world::weatherHash(i));
        session::refreshWorld();
      };
      rows.push_back(r);
    }
    {
      Row r;
      r.label = "Move Clip Earlier";
      r.desc = "Swap this clip with the one before it. Or drag it on the project bar.";
      r.activate = [] {
        moveClip(session::index(), session::index() - 1);
      };
      r.noUndo = true;
      rows.push_back(r);
      r.label = "Move Clip Later";
      r.desc = "Swap this clip with the one after it.";
      r.activate = [] { moveClip(session::index(), session::index() + 1); };
      rows.push_back(r);
    }
    {
      Row r;
      r.label = "Remove Clip from Project";
      r.desc = "The recording itself is kept in Clip Management.";
      r.activate = [] {
        if (g_project.clips.size() <= 1) { say("A project needs at least one clip."); return; }
        int i = session::index();
        confirm(tr("Remove this clip from the project?", "ask"), [i] {
          saveUndo("");
          g_project.clips.erase(g_project.clips.begin() + i);
          stageClip(std::min(i, int(g_project.clips.size()) - 1));
        });
      };
      r.noUndo = true;
      rows.push_back(r);
    }
    break;
  }
  case 4: { // EXPORT
    {
      Row r;
      r.label = "Format";
      r.desc = "PNG Sequence needs nothing else. Every other format uses ffmpeg.exe.";
      r.value = [] { return std::string(exporter::formatName(g_export.format)); };
      r.adjust = [](int d) {
        int n = int(exporter::Format::Count);
        g_export.format = exporter::Format((int(g_export.format) + d + n) % n);
      };
      rows.push_back(r);
    }
    {
      Row r;
      r.label = "Frame Rate";
      r.desc = "Frames per second of the video.";
      r.value = [] { return std::to_string(g_export.fps) + " fps"; };
      r.adjust = [](int d) {
        static const int f[] = {24, 30, 60};
        int i = g_export.fps == 24 ? 0 : (g_export.fps == 30 ? 1 : 2);
        g_export.fps = f[(i + d + 3) % 3];
      };
      rows.push_back(r);
    }
    {
      Row r;
      r.label = "Quality";
      r.desc = "Higher quality makes larger files.";
      static const char *q[] = {"Good", "High", "Near Lossless"};
      r.value = [] { return std::string(q[g_export.quality]); };
      r.adjust = [](int d) { g_export.quality = (g_export.quality + d + 3) % 3; };
      rows.push_back(r);
    }
    {
      Row r;
      r.label = "Upscale";
      r.desc = "Render larger than the game's window with a high-quality (lanczos) scaler. Slow.";
      r.value = [] { return num(g_export.upscale, "%.1fx"); };
      r.adjust = [](int d) {
        static const float u[] = {1.f, 1.5f, 2.f};
        int i = g_export.upscale < 1.25f ? 0 : (g_export.upscale < 1.75f ? 1 : 2);
        g_export.upscale = u[(i + d + 3) % 3];
      };
      rows.push_back(r);
    }
    {
      Row r;
      r.label = "Motion Blur Samples";
      r.desc = "Blend several renders into each frame: real motion blur and smoother edges. Slower.";
      r.value = [] { return g_export.subframes <= 1 ? std::string("Off") : std::to_string(g_export.subframes); };
      r.adjust = [](int d) {
        static const int s[] = {1, 4, 8, 16};
        int i = 0;
        for (int k = 0; k < 4; ++k)
          if (s[k] == g_export.subframes) i = k;
        g_export.subframes = s[(i + d + 4) % 4];
      };
      rows.push_back(r);
    }
    {
      Row r;
      r.label = "Range";
      r.desc = "Export the whole project, or only the clip you are editing.";
      r.value = [] { return std::string(g_export.wholeProject ? "Whole Project" : "This Clip"); };
      r.adjust = [](int) { g_export.wholeProject = !g_export.wholeProject; };
      rows.push_back(r);
    }
    {
      Row r;
      r.label = "Export...";
      r.desc = "Choose where to save, then render. Esc / B cancels.";
      r.activate = [] { g_screen = Screen::Busy; };
      rows.push_back(r);
    }
    {
      Row r;
      r.label = "Save Project";
      r.desc = "Save keyframes, lights and settings.";
      r.activate = [] { say(g_project.save() ? "Project saved." : "Couldn't save the project."); };
      rows.push_back(r);
    }
    break;
  }
  }
  return rows;
}

const char *kTabs[] = {"CAMERA", "EFFECTS", "LIGHTING", "CLIP", "EXPORT"};
const char *kTitles[] = {"Camera", "Effects", "Lighting", "Clip", "Export"};

void drawGuides(const Settings &s) {
  // Aspect bars and grid, as Photo Studio shows them.
  const framing::Box box = framing::inside(s.aspect, W(), H());
  const float fx = box.x, fy = box.y, fw = box.w, fh = box.h;
  if (fy > 0.f) { rect(0, 0, W(), fy, 0x000000FF); rect(0, fy + fh, W(), fy, 0x000000FF); }
  if (fx > 0.f) { rect(0, 0, fx, H(), 0x000000FF); rect(fx + fw, 0, fx, H(), 0x000000FF); }
  if (s.grid)
    for (int i = 1; i < 3; ++i) {
      line(fx + fw * float(i) / 3.f, fy, fx + fw * float(i) / 3.f, fy + fh, withAlpha(col::Text, 0.35f), 1.f);
      line(fx, fy + fh * float(i) / 3.f, fx + fw, fy + fh * float(i) / 3.f, withAlpha(col::Text, 0.35f), 1.f);
    }
}

// On the Lighting tab: a lamp where each light is, with a line the way it points.
// Drawn over the scene, so one inside a car or behind a wall shows too.
void drawLightMarks() {
  for (const camtrack::LightMark &m : camtrack::lightMarks()) {
    float x = 0, y = 0;
    if (!game::worldToScreen(m.pos, &x, &y)) continue;
    x *= W();
    y *= H();
    const bool here = m.index == g_light;
    if (camtrack::lampShown(m.index)) { // the game draws its lamp there: only which one it is, beside it
      rect(x + 26.f, y - 40.f, 26.f, 26.f, withAlpha(col::Ink, 0.75f), 13.f);
      text(std::to_string(m.index + 1), x + 39.f, y - 37.f, Font::Bold, 18.f, col::Accent, Center);
      continue;
    }
    const uint32_t c = withAlpha(here ? col::Accent : col::Text, m.on ? 1.f : 0.45f), ink = withAlpha(col::Ink, 0.75f);
    const float r = here ? 15.f : 11.f;
    float ex = 0, ey = 0;
    if (game::worldToScreen(game::vec(m.pos.x + m.dir.x, m.pos.y + m.dir.y, m.pos.z + m.dir.z), &ex, &ey)) {
      ex *= W();
      ey *= H();
      line(x, y, ex, ey, ink, 6.f);
      line(x, y, ex, ey, c, 3.f);
      const float dx = ex - x, dy = ey - y, len = sqrtf(dx * dx + dy * dy);
      if (len > r + 14.f) { // its arrow head
        const float ux = dx / len, uy = dy / len, a = 11.f;
        line(ex, ey, ex - ux * a - uy * a * 0.6f, ey - uy * a + ux * a * 0.6f, c, 3.f);
        line(ex, ey, ex - ux * a + uy * a * 0.6f, ey - uy * a - ux * a * 0.6f, c, 3.f);
      }
    }
    for (int i = 0; i < 8; ++i) { // rays
      const float s = sinf(float(i) * 0.785398f), k = cosf(float(i) * 0.785398f);
      line(x + k * (r + 4.f), y + s * (r + 4.f), x + k * (r + 10.f), y + s * (r + 10.f), c, 2.5f);
    }
    rect(x - r - 2.f, y - r - 2.f, r * 2.f + 4.f, r * 2.f + 4.f, ink, r + 2.f);
    rect(x - r, y - r, r * 2.f, r * 2.f, c, r);
    text(std::to_string(m.index + 1), x, y - (here ? 12.f : 10.f), Font::Bold, here ? 20.f : 16.f, col::Ink, Center);
  }
}

// The project timeline: every clip end to end (trimmed, at its playback speed,
// crossfades overlapping), the clip being edited lit, a playhead over the film.
enum class Drag { None, Slider, Playhead, Start, End, Key, Speed, Strip, Clip };
Drag g_drag = Drag::None;
int g_dragItem = 0;      // row, keyframe, speed point or clip
float g_dragFrom = 0;    // where it was pressed
bool g_dragging = false; // moved far enough to count
bool g_dragSaved = false; // its undo step is saved
float g_dragT = 0;        // the playhead then, to snap to

const float kStripH = 26.f;
// The playhead: a line down the track, with a head above it to take hold of.
void drawPlayhead(float x, float y, float h, bool hot) {
  const float r = hot ? 9.f : 7.f, top = y - (hot ? 14.f : 12.f);
  rect(x - r, top, r * 2.f, 6.f, col::Focus, 2.f);
  for (float d = 5.f; top + d < y; d += 1.f) { // narrowing to the line
    float half = fmaxf(1.5f, r * (1.f - (d - 5.f) / (y - top - 5.f)));
    rect(x - half, top + d, half * 2.f, 1.5f, col::Focus);
  }
  rect(x - 1.5f, y, 3.f, h, col::Focus);
}
bool overStrip();
int stripGap(); // where a dragged clip would go in, or -1
void drawProjectStrip(float x, float y, float w) {
  double total = 0;
  const std::vector<Piece> list = layout(total);
  const int n = int(list.size()), now = session::index();
  if (total <= 0.0) return;
  const float h = kStripH, gap = 4.f;
  panel(x - 16.f, y - 34.f, w + 32.f, h + 46.f, 0.9f);
  text(tr("Project", "text"), x, y - 28.f, Font::Condensed, 20.f, col::TextMed);
  const double at = list[size_t(now)].at + warpOf(now).filmAt(g_t);
  text(fmtTime(float(at)) + " / " + fmtTime(float(total)), x + w, y - 28.f, Font::Mono, 20.f, col::TextMed, Right);
  auto px = [&](double film) { return x + w * float(film / total); };
  const int gapAt = stripGap();
  const uint32_t mark = withAlpha(col::Text, 0.75f);
  for (int i = 0; i < n; ++i) {
    const Piece &p = list[size_t(i)];
    if (p.len <= 0.0) continue;
    const float cx = px(p.at), bw = fmaxf(2.f, px(p.at + p.len - p.cross) - cx - gap);
    const bool on = i == now, lifted = gapAt >= 0 && i == g_dragItem;
    rect(cx, y, bw, h, on ? withAlpha(col::Accent, lifted ? 0.35f : 0.85f) : withAlpha(col::Text, lifted ? 0.1f : 0.22f), 2.f);
    std::string label = std::to_string(i + 1) + "  " + g_project.clips[size_t(i)].name;
    if (bw > 40.f)
      text(fit(label, Font::Condensed, 18.f, bw - 12.f), cx + 6.f, y + 3.f, Font::Condensed, 18.f,
           on ? col::Text : col::TextMed);
    float in = 0, out = 0;
    fadesOf(i, in, out);
    if (in > 0.f) line(cx, y + h, fminf(cx + bw, px(p.at + in)), y, mark);
    if (out > 0.f) line(fmaxf(cx, px(p.at + p.len - out) - gap), y, cx + bw, y + h, mark);
    if (p.cross > 0.f) { // over the start of the next one
      const float a = px(p.at + p.len - p.cross), b = px(p.at + p.len);
      rect(a, y, b - a, h, withAlpha(col::Accent, 0.35f), 2.f);
      line(a, y, b, y + h, mark);
      line(a, y + h, b, y, mark);
    }
  }
  if (gapAt >= 0) { // a clip being moved: where it goes in, and the clip under the pointer
    const float gx = gapAt < n ? px(list[size_t(gapAt)].at) - gap * 0.5f : x + w;
    rect(gx - 2.f, y - 4.f, 4.f, h + 8.f, col::Warning, 2.f);
    const std::string name = fit(g_project.clips[size_t(g_dragItem)].name, Font::Condensed, 18.f, 220.f);
    const float tw = measure(name, Font::Condensed, 18.f) + 20.f;
    rect(g_ptr.x + 14.f, y - 34.f, tw, 26.f, col::Accent, 3.f);
    text(name, g_ptr.x + 24.f, y - 32.f, Font::Condensed, 18.f, col::Ink);
  } else {
    drawPlayhead(px(at), y, h + 4.f, overStrip());
  }
}

// The place on the project strip at k (0..1): which clip, and the time in it.
// Within `reach` (also 0..1) of a clip's start, that start.
bool stripAt(float k, int &index, float &t, float reach = 0.f) {
  double total = 0;
  const std::vector<Piece> list = layout(total);
  const double film = double(clampf(k, 0.f, 1.f)) * total;
  index = -1;
  double at = film;
  for (size_t i = 0; i < list.size(); ++i) {
    if (list[i].len <= 0.0) continue; // couldn't be read
    if (index < 0 || film >= list[i].at) index = int(i), at = film;
    if (fabs(film - list[i].at) <= double(reach) * total) { index = int(i); at = list[i].at; }
  }
  if (index >= 0) t = float(warpOf(index).clipAt(at - list[size_t(index)].at));
  return index >= 0;
}

// ---- The mouse on the project view ----------------------------------------------
const float kPx = 48.f, kPy = 48.f, kPw = 520.f, kRowH = 40.f; // the panel, top left
const float kSliderW = 140.f;
const float kRowMore = 30.f;  // a selected switch's or stepper's second line
const float kStepBox = 24.f;  // a stepper's arrows
const float kLineX = 64.f, kLineH = 40.f;                        // the timeline
float lineY() { return H() - 150.f; }
float lineW() { return W() - 128.f; }
// Rows the panel shows: as many as fit, with a two-line description under them,
// above the timeline and, with more than one clip, the project strip over it.
size_t descLines() { return lang::english() ? 2 : 3; } // most languages need more room
int visibleRows() {
  const float top = lineY() - (g_project.clips.size() > 1 ? 130.f : 44.f); // as drawTimeline draws them
  return std::min(14, std::max(4, int((top - 12.f - kPy - 120.f - 34.f - 26.f * float(descLines()) - kRowMore) / kRowH)));
}
int g_rowScroll = 0;
// The second line opens for the keys and the controller only: under the mouse,
// rows opening and closing would slide the others out from under the pointer.
bool g_rowOpen = true;
float rowMore(const std::vector<Row> &rows, int i) {
  return i == g_row && g_rowOpen && i < int(rows.size()) && (rows[size_t(i)].toggle || rows[size_t(i)].count) ? kRowMore : 0.f;
}
// The row at a height on screen, or -1.
int rowAt(const std::vector<Row> &rows, float y) {
  float top = kPy + 116.f;
  for (int i = g_rowScroll; i < int(rows.size()) && i < g_rowScroll + visibleRows(); ++i) {
    const float h = kRowH + rowMore(rows, i);
    if (y >= top && y < top + h) return i;
    top += h;
  }
  return -1;
}
// A one-line row's value; a selected stepper says where in the list it is too.
std::string valueOf(const Row &r, bool focused) {
  std::string v = tr(r.value(), "value");
  if (focused && r.count) v += "   " + std::to_string(r.count().first) + " / " + std::to_string(r.count().second);
  return v;
}
float g_tabEdges[10] = {};                                       // as last drawn


// The part of the clip the timeline shows: all of it when another clip opens.
timeline::View g_view;
uint32_t g_viewOf = 0;
float g_viewT = 0; // the playhead last frame: the view goes after it when it moves
timeline::Track track(float dur) {
  if (const ProjectClip *pc = session::pclip(); pc && pc->id != g_viewOf) {
    g_viewOf = pc->id;
    g_view = {};
  }
  g_view.clamp(dur);
  return {kLineX, lineY(), lineW(), kLineH, g_view.from, g_view.length(dur)};
}

std::vector<float> keyTimes(const ProjectClip &pc) {
  std::vector<float> t;
  for (const Keyframe &k : pc.keys) t.push_back(k.t);
  return t;
}
std::vector<float> speedTimes(const ProjectClip &pc) {
  std::vector<float> t;
  for (const SpeedPoint &r : pc.ramp) t.push_back(r.t);
  return t;
}

// What a press on the timeline would take hold of.
Drag timelineAt(const ProjectClip &pc, float dur, int &item) {
  if (!g_ptr.on || !g_ptr.seen) return Drag::None;
  using timeline::Part;
  switch (timeline::partAt(keyTimes(pc), speedTimes(pc), session::start(), session::end(), track(dur), g_ptr.x, g_ptr.y, item)) {
  case Part::Playhead: return Drag::Playhead;
  case Part::Start: return Drag::Start;
  case Part::End: return Drag::End;
  case Part::Key: return Drag::Key;
  case Part::Speed: return Drag::Speed;
  default: return Drag::None;
  }
}
// The space over the project strip belongs to its playhead, the strip to its clips.
bool overStrip() {
  if (g_drag != Drag::None) return g_drag == Drag::Strip;
  return g_project.clips.size() > 1 && over(kLineX - 10.f, lineY() - 114.f, lineW() + 20.f, 18.f);
}
int stripClip() { // the clip on the strip under the pointer, or -1
  if (g_project.clips.size() < 2 || !over(kLineX, lineY() - 96.f, lineW(), kStripH + 4.f)) return -1;
  int i = -1;
  float t = 0;
  return stripAt((g_ptr.x - kLineX) / lineW(), i, t) ? i : -1;
}
int stripGap() {
  if (g_drag != Drag::Clip || !g_dragging) return -1;
  double total = 0;
  const std::vector<Piece> list = layout(total);
  int gap = 0;
  for (size_t i = 0; i < list.size(); ++i)
    if (kLineX + lineW() * float((list[i].at + (list[i].len - list[i].cross) * 0.5) / total) < g_ptr.x) gap = int(i) + 1;
  return gap;
}
// The button let go over the strip: the clip goes there, or a click opens it.
void dropClip() {
  const int gap = stripGap();
  if (gap >= 0) {
    moveClip(g_dragItem, gap > g_dragItem ? gap - 1 : gap);
    return;
  }
  int i = -1;
  float t = 0;
  if (!stripAt((g_ptr.x - kLineX) / lineW(), i, t)) return;
  g_playing = false;
  if (i != session::index()) keepView();
  resumeAt(i, t);
}

void drawPointer() {
  if (!g_ptr.on || !g_ptr.seen) return;
#ifndef _WIN32
  if (!lnx::drawsPointer()) return;
#endif
  for (int pass = 0; pass < 2; ++pass) { // ink edge, then white
    float o = pass ? 0.f : 1.5f;
    for (int i = 0; i < 20; ++i)
      rect(g_ptr.x - o, g_ptr.y + float(i) - o, 1.f + float(i) * 0.66f + o * 2.f, 1.f + o * 2.f, pass ? col::Text : col::Ink);
  }
}

// Seconds between the ruler's marks: the first round step at least 90 px wide.
float rulerStep(const timeline::Track &k) {
  for (float s : {0.1f, 0.2f, 0.5f, 1.f, 2.f, 5.f, 10.f, 15.f, 30.f, 60.f, 120.f, 300.f})
    if (k.w * s / k.span >= 90.f) return s;
  return 600.f;
}

void drawTimeline() {
  const Clip *c = session::clip();
  ProjectClip *pc = session::pclip();
  if (!c || !pc) return;
  const float x = kLineX, y = lineY(), w = lineW(), h = kLineH;
  if (g_project.clips.size() > 1) drawProjectStrip(x, y - 44.f - 52.f, w);
  panel(x - 16.f, y - 44.f, w + 32.f, h + 64.f, 0.9f);
  const float dur = fmaxf(0.01f, c->duration());
  const timeline::Track k = track(dur);
  // Header: clip name, time.
  text(fit(pc->name, Font::Condensed, 22.f, w * 0.33f), x, y - 34.f, Font::Condensed, 22.f, col::Text);
  text(fmtTime(g_t) + " / " + fmtTime(dur), x + w, y - 34.f, Font::Mono, 22.f, col::Text, Right);
  if (pc->in > 0.f || pc->out > 0.f)
    text(trf("Kept {start} - {end}", {{"start", fmtTime(session::start())}, {"end", fmtTime(session::end())}}), x + w * 0.5f + 120.f, y - 33.f,
         Font::Condensed, 20.f, col::TextMed, Right);
  if (g_view.zoomed(dur)) text(trf("Zoom {times}", {{"times", num(dur / k.span, "%.1fx")}}), x + w * 0.5f + 160.f, y - 33.f, Font::Condensed, 20.f, col::TextMed);

  pushClip(x - 14.f, y - 18.f, w + 28.f, h + 38.f); // zoomed in, much of it lies outside
  // The ruler, under the track.
  const float every = rulerStep(k);
  for (int i = int(ceilf(k.from / every)); float(i) * every <= k.from + k.span; ++i) {
    const float t = float(i) * every, px = k.px(t);
    rect(px - 0.5f, y + h + 2.f, 1.f, 5.f, withAlpha(col::Text, 0.4f));
    if (px + 40.f < x + w)
      text(every < 1.f ? num(t, "%.1f") : std::to_string(int(t) / 60) + ":" + (int(t) % 60 < 10 ? "0" : "") + std::to_string(int(t) % 60),
           px + 4.f, y + h + 2.f, Font::Mono, 13.f, col::TextMed);
  }
  // Track, trimmed parts dimmed.
  const float hx = k.px(session::start()), ox = k.px(session::end()), left = k.px(0.f), right = k.px(dur);
  rect(left, y + h * 0.5f - 1.5f, right - left, 3.f, withAlpha(col::Text, 0.3f));
  rect(hx, y + h * 0.5f - 1.5f, ox - hx, 3.f, withAlpha(col::Text, 0.8f));
  // Fades and the crossfade, as slopes.
  {
    float in = 0, out = 0;
    fadesOf(session::index(), in, out);
    const float cross = crossAfter(session::index());
    if (in > 0.f || out > 0.f || cross > 0.f) {
      const film::Warp warp = warpOf(session::index());
      const uint32_t slope = withAlpha(col::Text, 0.6f);
      if (in > 0.f) line(hx, y + h, k.px(float(warp.clipAt(in))), y, slope);
      if (out > 0.f) line(k.px(float(warp.clipAt(warp.length() - out))), y, ox, y + h, slope);
      if (cross > 0.f) {
        const float a = k.px(float(warp.clipAt(warp.length() - cross)));
        rect(a, y, ox - a, h, withAlpha(col::Accent, 0.25f));
        line(a, y, ox, y + h, slope);
        line(a, y + h, ox, y, slope);
      }
    }
  }
  // Trim handles, just outside the kept part.
  int hotItem = -1;
  const Drag hot = g_drag != Drag::None ? g_drag : timelineAt(*pc, dur, hotItem);
  if (g_drag == Drag::Key || g_drag == Drag::Speed) hotItem = g_dragItem;
  if (hx > left) rect(left, y, hx - left, h, withAlpha(col::Ink, 0.45f));
  if (right > ox) rect(ox, y, right - ox, h, withAlpha(col::Ink, 0.45f));
  rect(hx - 8.f, y, 8.f, h, hot == Drag::Start ? col::Focus : withAlpha(col::Text, 0.8f), 2.f);
  rect(ox, y, 8.f, h, hot == Drag::End ? col::Focus : withAlpha(col::Text, 0.8f), 2.f);
  // The speed: a line from the bottom (stopped) to the top (200%), its points along the bottom.
  if (!pc->ramp.empty()) {
    float was = 0.f;
    for (float px = fmaxf(x, left); px <= fminf(x + w, right); px += 8.f) {
      const float at = y + h - 2.f - (h - 4.f) * film::speedAt(*pc, k.time(px)) / film::kFastest;
      if (px > fmaxf(x, left)) line(px - 8.f, was, px, at, withAlpha(col::Warning, 0.55f), 1.5f);
      was = at;
    }
    for (size_t i = 0; i < pc->ramp.size(); ++i) {
      const float px = k.px(pc->ramp[i].t);
      const bool here = fabsf(pc->ramp[i].t - g_t) <= 0.05f || (hot == Drag::Speed && hotItem == int(i));
      rect(px - 5.f, y + h - 7.f, 10.f, 10.f, here ? col::Focus : col::Warning, 2.f);
    }
  }
  // Keyframes: diamonds (squares), pink.
  for (size_t i = 0; i < pc->keys.size(); ++i) {
    const float px = k.px(pc->keys[i].t);
    const bool here = fabsf(pc->keys[i].t - g_t) <= 0.04f || (hot == Drag::Key && hotItem == int(i));
    rect(px - 6.f, y + h * 0.5f - 6.f, 12.f, 12.f, here ? col::Focus : col::Accent, 2.f);
  }
  drawPlayhead(k.px(g_t), y, h, hot == Drag::Playhead);
  popClip();
}

// ---- Fades on screen -----------------------------------------------------------
// Two scenes can't be drawn at once. Playing on through a crossfade, the last
// picture of the clip that ends is held and thins out over the next one; the
// export blends the two moving.
struct Dissolve {
  enum { None, Asked, Ready, Over } state = None;
  std::string file;
  uint32_t stamp = 0, into = 0; // the clip it lies over
  int frames = 0;
  double at = 0;
  float shape = 16.f / 9.f; // of the picture: the whole screen
} g_dissolve;

void dropDissolve() {
  if (g_dissolve.state == Dissolve::Asked) capture::cancel();
  g_dissolve.state = Dissolve::None;
}
// Called each frame at the start of a crossfade, the clip held: true once its
// picture is up (or can't be had), and the next clip may come in under it.
bool pictureHeld() {
  Dissolve &d = g_dissolve;
  if (d.state == Dissolve::None) {
    thumbs::drop();
    if (!capture::install()) return true;
    capture::request();
    d.state = Dissolve::Asked;
    d.at = game::now();
    return false;
  }
  if (d.state == Dissolve::Asked) {
    if (!capture::done()) {
      if (game::now() - d.at < 0.7) return false;
      dropDissolve();
      return true;
    }
    uint32_t w = 0, h = 0;
    std::vector<uint8_t> little;
    if (capture::ok()) little = thumbs::shrink(capture::pixels().data(), capture::width(), capture::height(), w, h, true);
    if (h) d.shape = float(capture::width()) / float(capture::height());
    static uint32_t s_count = 0;
    ++s_count;
    d.file = paths::sub("Temp") + "\\crossfade" + (s_count & 1 ? "1" : "2") + ".jpg"; // the last one may still be being read
    if (little.empty() || !thumbs::writeJpeg(d.file, little, w, h)) {
      d.state = Dissolve::None;
      return true;
    }
    d.stamp = s_count;
    d.frames = 0;
    d.state = Dissolve::Ready;
    return false;
  }
  return ++d.frames > 3; // drawn over the same picture until it is surely there
}

void drawFades() {
  const int i = session::index();
  const film::Warp warp = warpOf(i);
  const double at = warp.filmAt(g_t);
  Dissolve &d = g_dissolve;
  float o = d.state == Dissolve::Ready ? 1.f : 0.f;
  if (d.state == Dissolve::Over) {
    const int prev = nextPlayable(i, -1);
    const float cross = prev >= 0 ? crossAfter(prev) : 0.f;
    if (d.into == session::pclip()->id && at < cross) o = 1.f - float(at) / cross;
    else d.state = Dissolve::None;
  }
  if (o > 0.f) {
    const float w = H() * d.shape;
    image(d.file, d.stamp, (W() - w) * 0.5f, 0.f, w, H(), o);
  }
  if (g_editCam || g_moveLight) return; // the shot in full while it is framed
  float in = 0, out = 0;
  fadesOf(i, in, out);
  const float gain = film::fadeGain(at, warp.length(), in, out);
  if (gain < 1.f) rect(0.f, 0.f, W(), H(), withAlpha(0x000000FF, 1.f - gain));
}

void progressPanel(int done, int total, const char *status) {
  backdrop(0.0f);
  float w = 640.f, x = (W() - w) * 0.5f, y = H() - 220.f;
  panel(x, y, w, 128.f);
  text(fit(tr(status, "status"), Font::Condensed, 28.f, w - 220.f), x + 32.f, y + 24.f, Font::Condensed, 28.f, col::Text);
  char b[48];
  static float s_from = 0.f;
  if (done <= 0) s_from = vui::time();
  if (total > 0) {
    snprintf(b, sizeof(b), "%d / %d", done, total);
    text(b, x + w - 32.f, y + 26.f, Font::Mono, 24.f, col::TextMed, Right);
  }
  std::string left = tr("Esc / B cancels", "text");
  if (done >= 5 && done < total) {
    int s = int((vui::time() - s_from) / float(done) * float(total - done) + 0.5f);
    snprintf(b, sizeof(b), "%d:%02d", s / 60, s % 60);
    left = trf("About {time} left.", {{"time", b}}) + "  " + left;
  }
  text(left, x + 32.f, y + 94.f, Font::Regular, 18.f, col::TextMed);
  rect(x + 32.f, y + 84.f, w - 64.f, 3.f, withAlpha(col::Text, 0.3f));
  rect(x + 32.f, y + 84.f, (w - 64.f) * float(done) / float(total > 0 ? total : 1), 3.f, col::Accent);
}

// ---- The clips' radio (radiofile.h) ---------------------------------------------
// The game plays the station for as long as the clip lasts, with the world held
// still, and that is kept as the clip's radio. Blocks, drawing its own frames.
// `why` is empty when it was cancelled.
bool fetchRadio(const ProjectClip &pc, float seconds, std::string &why) {
  why.clear();
  const uint32_t station = stationFor(pc);
  if (!station || seconds <= 0.f) return false;
  const radio::Moment was = noteOf(pc.path);
  const float from = pc.radio < 0 ? fminf(was.from, seconds) : 0.f;
  const std::string file = radio::soundFor(pc.path, pc.radio), name = radio::nameOf(station), status = trf("Getting the Radio: {station}", {{"station", name}});
  sound::stop();
  music::stop();
  session::setInput(false);
  bool cancelled = false;
  auto frame = [&](float done) { // one game frame
    vui::beginFrame();
    progressPanel(int(done * 10.f), int(seconds * 10.f), status.c_str());
    vui::endFrame();
    camdrive::endTick();
    scriptWait(0);
    game::beginTick();
    input::beginFrame();
    actions::blockThisFrame();
    nat::hideHudThisFrame(paths::iniInt("PhotoModeFlag", 1) == 1);
    session::show(g_t, false, true);
    holdWorld(0.f);
    sound::muteGame(false); // what is muted can't be kept
    if (input::keyPressed(VK_ESCAPE) || input::padPressed(B)) cancelled = true;
  };
  // The player's own radio first: no distance, no car around it. Else the car they are in.
  Entity car{};
  for (const auto &tg : replay::targets())
    if (tg.kind == EntityKind::Player) {
      const Entity p = replay::actorOf(tg.id);
      if (nat::exists(p) && nat::inAnyVehicle(p)) car = nat::vehicleOf(p);
    }
  if (!nat::exists(car)) car = game::playerVehicle();
  bool saved = false;
  int played = 0;
  for (int go = 0; go < 2 && !saved && !cancelled; ++go) {
    const Entity who = go ? car : game::playerPed();
    const char *what = go ? "the car" : "the player";
    if (!nat::exists(who)) continue;
    const bool took = radio::tune(who, station);
    const float t0 = vui::time();
    while (!cancelled && vui::time() - t0 < 4.f && !(nat::radioOn(who) && radio::stationOf(who) == station)) frame(0.f);
    const bool on = nat::radioOn(who) && radio::stationOf(who) == station;
    game::log("radio: %s tuned to %08X \"%s\": %s, on %d, station %08X after %.1f s", what, station, name.c_str(), took ? "taken" : "refused",
              nat::radioOn(who) ? 1 : 0, radio::stationOf(who), vui::time() - t0);
    if (on && !cancelled) {
      ++played;
      if (pc.radio < 0) radio::skipTo(station, was);
      const float t1 = vui::time();
      while (!cancelled && vui::time() - t1 < 0.7f) frame(0.f); // the crackle of tuning in passes
      sound::startRecording();
      const float t2 = vui::time();
      while (!cancelled && !sound::heard() && vui::time() - t2 < 4.f) frame(0.f);
      const bool heard = sound::heard();
      const float t3 = vui::time();
      float at = from, loudest = 0.f;
      while (heard && !cancelled && at < seconds) {
        at = from + (vui::time() - t3);
        sound::mark(fminf(at, seconds));
        loudest = fmaxf(loudest, radio::loudness(who));
        frame(at);
      }
      if (cancelled || !heard) sound::dropRecording();
      else {
        const auto state = sound::stopCapture(file, seconds);
        const float t4 = vui::time();
        while (!*state && vui::time() - t4 < 10.f) frame(seconds);
        saved = *state == 1;
      }
      radio::Moment is;
      radio::playing(who, is);
      game::log("radio: %s: %s; loudness up to %.2f, song %08X \"%s\" (recorded %08X)", what, saved ? "kept" : cancelled ? "cancelled" : heard ? "silent" : "no sound arrived",
                loudest, is.song, radio::textOf(is.song).c_str(), pc.radio < 0 ? was.song : 0u);
    }
    radio::release(who);
  }
  sound::forget(file);
  if (!saved && !cancelled) why = trf(played ? "The game played {station}, but no sound came through." : "The game wouldn't play {station} here.", {{"station", name}});
  return saved;
}

// Before an export: what is still missing. False when cancelled.
bool fetchMissingRadio(std::string &why) {
  for (ProjectClip &pc : g_project.clips) {
    if (!stationFor(pc) || pc.radioVolume <= 0.f) continue;
    if (GetFileAttributesA(radio::soundFor(pc.path, pc.radio).c_str()) != INVALID_FILE_ATTRIBUTES) continue;
    Clip c;
    if (!loadClip(pc.path, c, true)) continue;
    std::string no;
    if (fetchRadio(pc, c.header.duration, no)) continue;
    if (no.empty()) return false;
    why = no; // the export goes on without it
  }
  return true;
}

void doExport() {
  camtrack::showLamp(-1); // never in the video
  thumbs::drop(); // the export grabs frames of its own
  dropDissolve();
  std::string path;
  // The project stays staged: the export opens its clips instantly.
  if (!exporter::chooseDestination(g_project, g_export, path)) { // cancelled: everything is as it was
    g_screen = Screen::Project;
    return;
  }
  keepView();
  const camtrack::Pose view = g_lastPose;
  const float at = g_t;
  g_project.save();
  std::string err, noRadio;
  g_export.clip = std::max(0, g_export.clip);
  if (!fetchMissingRadio(noRadio)) {
    say("Export cancelled.");
    g_screen = Screen::Project;
    return;
  }
  logfile::doing("exporting");
  bool ok = exporter::run(g_project, g_export, path, progressPanel, &err);
  static const std::string kGrab = "Frame grab failed: ";
  if (err.compare(0, kGrab.size(), kGrab) == 0) err = trf("Frame grab failed: {reason}", {{"reason", tr(err.substr(kGrab.size()), "error")}});
  say(ok ? trf("Export finished: {file}", {{"file", path}}) + (noRadio.empty() ? "" : "\n" + tr("Without radio.", "say") + " " + noRadio) : tr(err, "error"), 6.f);
  // Back to the same moment and the same view.
  if (stageClip(std::max(0, g_export.clip))) {
    g_t = clampf(at, session::first(), session::clip()->duration());
    if (!session::gameCamera() && session::pclip()->keys.empty()) {
      session::setCamera(view);
      SequencePushToEngine(0.f);
    }
  }
  g_screen = Screen::Project;
}

void drawPanel(const std::vector<Row> &rows) {
  const int n = int(rows.size());
  // Photo Studio panel, top left (image 2).
  const float px = kPx, py = kPy, pw = kPw, rowH = kRowH;
  const int visible = visibleRows();
  int &scroll = g_rowScroll;
  scroll = std::min(std::max(scroll, 0), std::max(0, n - visible));
  if (g_row < scroll) scroll = g_row;
  if (g_row >= scroll + visible) scroll = g_row - visible + 1;
  int shown = std::min(n, visible);
  // The focused row's description sits inside the panel, under the rows (up to two lines).
  const float descPx = 20.f, descLine = 26.f;
  std::vector<std::string> desc = n ? wrapLines(tr(rows[size_t(g_row)].desc, "desc"), descPx, pw - 48.f, descLines()) : std::vector<std::string>{};
  float rowsBottom = 120.f + float(shown) * rowH + rowMore(rows, g_row);
  float ph = rowsBottom + (desc.empty() ? 16.f : 20.f + float(desc.size()) * descLine + 14.f);
  panel(px, py, pw, ph);
  // Tabs: L1 [..] R1, the strip squeezed to fit between the two glyphs.
  float tx = px + 20.f;
  const bool tabKeys = !g_editCam && !g_moveLight; // they roll the camera then
  tx += (tabKeys ? glyph(tx, py + 18.f, g(Act::PrevTab), 16.f) : glyphWidth(g(Act::PrevTab), 16.f)) + 14.f;
  float rbW = glyphWidth(g(Act::NextTab), 16.f), rbX = px + pw - 20.f - rbW;
  static const bool s_lightsTab = paths::iniInt("EditorLights", 1) == 1;
  std::vector<std::string> tabs;
  for (int i = 0; i < 5; ++i)
    if (i != 2 || s_lightsTab) tabs.push_back(tr(kTabs[i], "tab"));
  std::vector<const char *> tabNames;
  for (const std::string &t : tabs) tabNames.push_back(t.c_str());
  tabStrip(tx, py + 18.f, tabNames.data(), int(tabNames.size()), g_tab > 2 && !s_lightsTab ? g_tab - 1 : g_tab, 20.f, rbX - 14.f - tx, g_tabEdges);
  if (tabKeys) glyph(rbX, py + 18.f, g(Act::NextTab), 16.f);
  text(tr(kTitles[g_tab], "title"), px + 24.f, py + 62.f, Font::Condensed, 34.f, col::Text);
  if (Keyframe *k = keyHere()) {
    (void)k;
    text(tr("KEYFRAME", "text"), px + pw - 24.f, py + 74.f, Font::Condensed, 18.f, col::Accent, Right);
  }
  themeDivider(px + 24.f, py + 108.f, pw - 48.f);
  float nextY = py + 116.f;
  for (int i = scroll; i < n && i < scroll + visible; ++i) {
    const Row &r = rows[size_t(i)];
    const float ry = nextY, more = rowMore(rows, i);
    nextY += rowH + more;
    bool f = i == g_row;
    uint32_t tc = row(px + 8.f, ry, pw - 16.f, rowH - 4.f + more, f);
    // Everything stays inside the row: the label gets at most 60% of it, the
    // value what's left (shortened with an ellipsis), so nothing runs out of the panel.
    float inner = pw - 48.f;
    float room0 = (r.slider || r.value) ? inner * 0.6f : inner;
    if (!lang::english() && r.toggle) room0 = inner - 72.f; // only the switch is beside it
    else if (!lang::english() && r.value && !r.slider && more <= 0.f) // what a short value leaves
      room0 = fmaxf(room0, inner - 16.f - measure("\xE2\x80\xB9  " + valueOf(r, f) + "  \xE2\x80\xBA", Font::Regular, 20.f));
    std::string label = fit(tr(r.label, "row"), Font::Regular, 22.f, room0);
    float labelW = measure(label, Font::Regular, 22.f);
    text(label, px + 24.f, ry + 6.f, Font::Regular, 22.f, tc);
    if (more > 0.f) { // the second line: On or Off, or the choice, its place in the list and the arrows
      const float y2 = ry + rowH - 4.f, right = px + pw - 24.f;
      float x = right;
      if (r.count) {
        stepArrow(right - kStepBox, y2, kStepBox, true, tc);
        stepArrow(right - kStepBox * 2.f - 6.f, y2, kStepBox, false, tc);
        x = right - kStepBox * 2.f - 6.f - 21.f;
        const std::string of = std::to_string(r.count().second), at = std::to_string(r.count().first);
        for (const auto &p : {std::make_pair(of, 1.f), std::make_pair(std::string("/"), 0.5f), std::make_pair(at, 1.f)}) {
          text(p.first, x, y2 + 1.f, Font::Regular, 20.f, withAlpha(tc, p.second), Right);
          x -= measure(p.first, Font::Regular, 20.f) + 9.f;
        }
      }
      text(fit(tr(r.value(), "value"), Font::Regular, 20.f, x - px - 32.f), px + 24.f, y2 + 1.f, Font::Regular, 20.f, tc);
    }
    if (r.toggle) {
      toggle(px + pw - 24.f, ry + (rowH - 4.f - kSwitchH) * 0.5f, r.toggle());
    } else if (more > 0.f) {
      // a stepper's value is on its second line
    } else if (r.slider) {
      float sw = kSliderW;
      slider(px + pw - 24.f - sw, ry + rowH * 0.5f - 2.f, sw, r.slider(), f);
      float room = inner - sw - 12.f - labelW - 16.f;
      if (r.value && room > 20.f)
        text(fit(tr(r.value(), "value"), Font::Regular, 20.f, room), px + pw - 36.f - sw, ry + 7.f, Font::Regular, 20.f,
             f ? tc : col::TextMed, Right);
    } else if (r.value) {
      std::string v = valueOf(r, f);
      const char *lt = f && r.adjust ? "\xE2\x80\xB9  " : "", *gt = f && r.adjust ? "  \xE2\x80\xBA" : "";
      float room = inner - labelW - 16.f - measure(std::string(lt) + gt, Font::Regular, 20.f);
      v = std::string(lt) + fit(v, Font::Regular, 20.f, room > 20.f ? room : 20.f) + gt; // < value >
      text(v, px + pw - 24.f, ry + 7.f, Font::Regular, 20.f, f ? tc : col::TextMed, Right);
    }
  }
  // Description ("The movement speed of the camera."), inside the panel.
  if (!desc.empty()) {
    divider(px + 20.f, py + rowsBottom + 8.f, pw - 40.f);
    for (size_t i = 0; i < desc.size(); ++i)
      text(desc[i], px + 24.f, py + rowsBottom + 18.f + float(i) * descLine, Font::Regular, descPx, col::TextMed);
  }
  if (n > visible) { // more rows than fit
    float th = float(visible) * rowH + rowMore(rows, g_row);
    rect(px + pw - 6.f, py + 116.f + th * float(scroll) / float(n), 4.f, th * float(visible) / float(n), withAlpha(col::Text, 0.3f), 2.f);
  }
}

// ---- Photo Studio's Focus Guide --------------------------------------------------
// Drawn by the game into the scene, so it must be gone from every picture taken:
// off outside the paused Camera tab, and for a few frames before a clip's picture.
bool g_guideUp = false;   // we turned it on
int g_guideDown = 99;     // ticks since it was last up
bool g_wantPicture = false;
bool guideWanted() {
  return g_focusGuide && g_open && g_screen == Screen::Project && g_tab == 0 && !g_hideUi && !g_playing && !g_wantPicture &&
         !thumbs::busy() && session::isOpen() && session::pclip() && settingsHere().dof;
}
void setGuide(bool on) {
  static int s_check = 0;
  if (on != g_guideUp) {
    if (on) nat::focusGuideStyle();
    nat::focusGuide(on);
    g_guideUp = on;
    s_check = on ? 3 : 0;
  } else if (s_check && --s_check == 0) {
    game::log("focus guide: asked for; the game says it is %s", nat::focusGuideOn() ? "on" : "off");
  }
  g_guideDown = on ? 0 : std::min(g_guideDown + 1, 99);
}

// The shot on screen as the project is left, for the menus. A few frames at most.
void takeProjectPicture() {
  camtrack::showLamp(-1);
  thumbs::drop();
  sound::stop();
  session::setInput(false);
  bool asked = false;
  for (int i = 0; i < 33 && (!asked || thumbs::busy()); ++i) {
    setGuide(false);
    if (!asked && g_guideDown > 3) {
      if (!thumbs::ask(g_project.path)) return;
      asked = true;
    }
    camdrive::endTick();
    scriptWait(0);
    game::beginTick();
    input::beginFrame();
    actions::blockThisFrame();
    nat::hideHudThisFrame(paths::iniInt("PhotoModeFlag", 1) == 1);
    session::show(g_t, false, true);
    thumbs::tick();
  }
  thumbs::drop();
}

void screenProject() {
  ProjectClip *pc = session::pclip();
  if (!pc) { go(Screen::Main); return; }
  g_export.clip = session::index();

  // Tabs: Q/E or LB/RB.
  static const bool s_lights = paths::iniInt("EditorLights", 1) == 1; // Photo Studio's own light system
  auto stepTab = [](int d) {
    do g_tab = (g_tab + d + 5) % 5;
    while (g_tab == 2 && !s_lights);
    g_row = 0;
    g_rowScroll = 0;
  };
  // Undo before anything holds a reference into the project.
  if (binds::pressed(Act::Undo) || hit("Undo")) undo(false);
  else if (binds::pressed(Act::Redo)) undo(true);
  pc = session::pclip();
  if (!pc || !session::clip()) { go(Screen::Main); return; }
  if (g_moveLight && (g_tab != 2 || g_light >= int(pc->lights.size()))) setMoveLight(false);
  if (binds::pressed(Act::MoveLight) || hit("Move Light")) {
    if (!g_moveLight && s_lights && !pc->lights.empty() && g_tab != 2) {
      g_tab = 2;
      g_row = g_rowScroll = 0;
    }
    setMoveLight(!g_moveLight);
  }
  if (binds::pressed(Act::EditCamera) || hit("Edit Camera") || hit("Done")) setEditCamera(!g_editCam);
  if (!g_ptr.down) {
    if (g_drag == Drag::Clip) dropClip();
    g_drag = Drag::None;
  }
  if (!g_editCam && !g_moveLight) {
    if (binds::pressed(Act::Split)) splitHere();
    if (binds::pressed(Act::Copy)) {
      if (keyHere()) copyKeys(false);
      else copyLook();
    }
    if (binds::pressed(Act::Paste)) {
      if (g_board.kind == Board::Empty) say("Nothing copied yet.");
      else if (g_board.kind == Board::Keys) pasteKeys();
      else pasteLook(false);
    }
  }
  pc = session::pclip(); // maybe another clip now
  if (!pc || !session::clip()) { go(Screen::Main); return; }
  if (g_ptr.pressed) {
    g_dragging = g_dragSaved = false;
    g_dragFrom = g_ptr.x;
    g_dragT = g_t;
    if (over(kPx, kPy + 8.f, kPw, 46.f)) // tabs
      for (int i = 0, tab = 0; tab < 5; ++tab) {
        if (tab == 2 && !s_lights) continue;
        if (g_ptr.x >= g_tabEdges[i * 2] - 8.f && g_ptr.x <= g_tabEdges[i * 2 + 1] + 8.f && tab != g_tab) {
          g_tab = tab;
          g_row = g_rowScroll = 0;
          break;
        }
        ++i;
      }
  }
  if (binds::pressed(Act::PrevTab)) stepTab(-1);
  if (binds::pressed(Act::NextTab)) stepTab(1);
  std::vector<Row> rows = rowsFor(g_tab);

  // Rows.
  int n = int(rows.size());
  if (n) {
    int moved = 0;
    if (up()) { g_row = (g_row + n - 1) % n; moved = -1; }
    if (down()) { g_row = (g_row + 1) % n; moved = 1; }
    g_row = std::min(std::max(g_row, 0), n - 1);
    if (moved) followFocus(g_rowScroll, g_row, n, visibleRows(), moved);
    int step = (left() ? -1 : 0) + (right() ? 1 : 0);
    bool act = accept();
    if (moved || step || act) g_rowOpen = true;
    if (g_ptr.on && g_ptr.moved) g_rowOpen = false;
    const int fits = visibleRows();
    if (!g_hideUi && over(kPx, kPy + 116.f, kPw, float(fits) * kRowH + rowMore(rows, g_row)) && g_drag == Drag::None) {
      if (int wheel = input::mouseWheel()) {
        g_rowScroll = std::min(std::max(g_rowScroll - wheel, 0), std::max(0, n - fits));
        g_row = std::min(std::max(g_row, g_rowScroll), std::min(n, g_rowScroll + fits) - 1);
      }
      const int i = rowAt(rows, g_ptr.y);
      const bool open = i >= 0 && rowMore(rows, i) > 0.f; // clicked as it was drawn
      if (i >= 0 && (g_ptr.moved || g_ptr.pressed)) g_row = i;
      if (i >= 0 && g_ptr.pressed) {
        const Row &c = rows[size_t(i)];
        const float right = kPx + kPw - 24.f;
        if (c.slider && c.set && g_ptr.x >= right - kSliderW - 10.f) {
          g_drag = Drag::Slider;
          g_dragItem = i;
        } else if (c.activate) {
          act = true;
        } else if (c.adjust && c.slider) {
          if (g_ptr.x >= right - kSliderW - 10.f) step = g_ptr.x < right - kSliderW * (1.f - c.slider()) ? -1 : 1;
        } else if (open && c.count) { // its two arrows
          if (g_ptr.x >= right - kStepBox * 2.f - 6.f) step = g_ptr.x < right - kStepBox - 3.f ? -1 : 1;
        } else if (c.adjust && c.value) { // < value >: its left half goes back, its right half on
          float vw = measure("\xE2\x80\xB9  " + valueOf(c, true) + "  \xE2\x80\xBA", Font::Regular, 20.f);
          if (g_ptr.x >= right - vw - 12.f) step = g_ptr.x < right - vw * 0.5f ? -1 : 1;
        }
      }
    }
    Row &r = rows[size_t(g_drag == Drag::Slider ? std::min(g_dragItem, n - 1) : g_row)];
    // Export settings are the editor's, not the project's.
    const bool undoable = !r.noUndo && g_tab != 4;
    if (g_drag == Drag::Slider) {
      g_row = std::min(g_dragItem, n - 1);
      if (undoable && !g_dragSaved) saveUndo("");
      g_dragSaved = true;
      if (r.set) r.set(clampf((g_ptr.x - (kPx + kPw - 24.f - kSliderW)) / kSliderW, 0.f, 1.f));
    } else if (step && r.adjust) {
      if (undoable) saveUndo(r.label);
      static double s_stepAt = 0;
      const double now = game::now(), gap = now - s_stepAt;
      s_stepAt = now;
      const float before = r.slider ? r.slider() : 0.f;
      r.adjust(step);
      if (r.slider) { // held: faster and faster
        const Repeat &key = step < 0 ? g_rLeft : g_rRight;
        const int more = held::extra(key.since < 0 ? 0.f : float(now - key.since), float(gap), fabsf(r.slider() - before));
        if (more) r.adjust(step * more);
      }
    } else if (act && r.activate) {
      if (undoable) saveUndo(r.label);
      r.activate();
      rows = rowsFor(g_tab); // the list may have changed (lights added / removed)
      n = int(rows.size());
      g_row = std::min(g_row, n - 1);
    }
  }
  if (g_screen != Screen::Project) return; // a row opened another screen
  // A row may have staged another clip (or failed to): look again.
  pc = session::pclip();
  if (!pc || !session::clip()) { go(Screen::Main); return; }

  // Timeline: play/pause, scrub, keys.
  const float dur = session::clip()->duration();
  if (binds::pressed(Act::Play) || hit("Play") || hit("Pause")) {
    g_playing = !g_playing;
    if (g_playing && (g_t >= session::end() - 0.01f || g_t < session::start())) g_t = session::start();
  }
  bool scrubbed = false;
  float scrubStep = binds::down(Act::ScrubFine) ? 1.f / 60.f : 1.f / 15.f;
  if (g_rScrubL.step(binds::down(Act::ScrubBack))) { g_t -= scrubStep; scrubbed = true; }
  if (g_rScrubR.step(binds::down(Act::ScrubForward))) { g_t += scrubStep; scrubbed = true; }
  const float first = session::first();
  const bool next = binds::pressed(Act::NextKeyframe);
  if (next || binds::pressed(Act::PrevKeyframe)) {
    float best = next ? 1e9f : -1e9f;
    for (const Keyframe &k : pc->keys)
      if (next ? (k.t > g_t + 0.05f && k.t < best) : (k.t < g_t - 0.05f && k.t > best)) best = k.t;
    if (fabsf(best) < 1e8f) { g_t = best; scrubbed = true; }
  }
  // Zoom the timeline: the wheel over it (with Shift, along it), or the camera's
  // zoom keys while the camera isn't being flown.
  if (!g_editCam && !g_moveLight) {
    const bool there = !g_hideUi && over(kLineX - 16.f, lineY() - 44.f, lineW() + 32.f, kLineH + 64.f);
    const timeline::Track k = track(dur);
    if (int wheel = there ? input::mouseWheel() : 0) {
      if (input::keyDown(VK_SHIFT)) g_view.from -= float(wheel) * k.span * 0.1f;
      else g_view.zoom(dur, clampf(k.time(g_ptr.x), k.from, k.from + k.span), powf(0.8f, float(wheel)));
    }
    if (binds::pressed(Act::ZoomIn)) g_view.zoom(dur, g_t, 0.5f);
    if (binds::pressed(Act::ZoomOut)) g_view.zoom(dur, g_t, 2.f);
  }
  // The mouse on the timeline and the project strip.
  if (!g_hideUi && g_ptr.pressed && g_drag == Drag::None) {
    g_drag = timelineAt(*pc, dur, g_dragItem);
    if (g_drag == Drag::Key) { // a click goes to it, a drag moves it
      g_t = pc->keys[size_t(g_dragItem)].t;
      scrubbed = true;
    } else if (g_drag == Drag::Speed) {
      g_t = pc->ramp[size_t(g_dragItem)].t;
      scrubbed = true;
    } else if (g_drag == Drag::None && overStrip()) {
      g_drag = Drag::Strip;
    } else if (g_drag == Drag::None && (g_dragItem = stripClip()) >= 0) {
      g_drag = Drag::Clip;
    }
  }
  if (g_drag != Drag::None && fabsf(g_ptr.x - g_dragFrom) > 4.f) g_dragging = true;
  const float at = (g_ptr.x - kLineX) / lineW(); // 0..1 along the project
  // On the clip: past an edge of a zoomed timeline, the view moves along.
  const timeline::Track line = track(dur);
  const float under = line.time(clampf(g_ptr.x, line.x - line.w * 0.02f, line.x + line.w * 1.02f));
  // Near a mark, on it, unless Shift is held.
  const bool loose = input::keyDown(VK_SHIFT);
  enum : unsigned { ToKeys = 1, ToEnds = 2, ToPlayhead = 4 };
  auto snapped = [&](float t, unsigned to) {
    if (loose) return t;
    std::vector<float> marks;
    if (to & ToKeys) marks = keyTimes(*pc);
    if (g_drag != Drag::Speed)
      for (float m : speedTimes(*pc)) marks.push_back(m);
    if (to & ToEnds) marks.insert(marks.end(), {session::start(), session::end()});
    if (to & ToPlayhead) marks.push_back(g_dragT);
    return timeline::snap(line, t, marks);
  };
  auto saveOnce = [] {
    if (!g_dragSaved) saveUndo("");
    g_dragSaved = true;
  };
  if (g_drag == Drag::Playhead) {
    g_t = clampf(snapped(under, ToKeys | ToEnds), first, dur);
    scrubbed = true;
  } else if (g_drag == Drag::Start && g_dragging) {
    saveOnce();
    trimStart(*pc, snapped(under, ToKeys | ToPlayhead));
    g_t = session::start(); // the picture shows the frame it will start on
    scrubbed = true;
  } else if (g_drag == Drag::End && g_dragging) {
    saveOnce();
    trimEnd(*pc, snapped(under, ToKeys | ToPlayhead));
    g_t = session::end();
    scrubbed = true;
  } else if (g_drag == Drag::Key && g_dragging && g_dragItem < int(pc->keys.size())) {
    float t = clampf(snapped(under, ToEnds | ToPlayhead), first, dur);
    bool free = true; // never onto another keyframe
    for (size_t i = 0; i < pc->keys.size(); ++i)
      if (int(i) != g_dragItem && fabsf(pc->keys[i].t - t) < 0.09f) free = false;
    if (free) {
      saveOnce();
      pc->keys[size_t(g_dragItem)].t = t;
      sortKeys(*pc);
      g_dragItem = std::max(0, keyAt(*pc, t, 0.04f));
      g_t = t;
      scrubbed = true;
    }
  } else if (g_drag == Drag::Speed && g_dragging && g_dragItem < int(pc->ramp.size())) {
    const float t = clampf(snapped(under, ToKeys | ToEnds | ToPlayhead), first, dur);
    bool free = true;
    for (size_t i = 0; i < pc->ramp.size(); ++i)
      if (int(i) != g_dragItem && fabsf(pc->ramp[i].t - t) < 0.11f) free = false;
    if (free) {
      saveOnce();
      pc->ramp[size_t(g_dragItem)].t = t;
      film::sortSpeedPoints(*pc);
      g_dragItem = std::max(0, film::speedPointAt(*pc, t));
      g_t = t;
      scrubbed = true;
    }
  } else if (g_drag == Drag::Strip) {
    int clipAt = -1;
    float t = 0;
    if (stripAt(at, clipAt, t, loose ? 0.f : 8.f / lineW()) && (clipAt == session::index() || enterClip(clipAt, true))) {
      g_t = t;
      scrubbed = true;
    }
  }
  // Jump: [ and ], Home / End, or LT+LB / RT+RB. From keyframe to keyframe, to
  // the clip's start or end, then on into the clip beside it. Last here, as it
  // may change the clip.
  if (int dir = (binds::pressed(Act::ClipEnd) ? 1 : 0) - (binds::pressed(Act::ClipStart) ? 1 : 0)) {
    float stop = 0.f;
    std::vector<float> marks = keyTimes(*session::pclip());
    for (float m : speedTimes(*session::pclip())) marks.push_back(m);
    if (timeline::nextStop(marks, g_t, session::start(), session::end(), dir, stop)) {
      g_t = stop;
      scrubbed = true;
    } else {
      int beside = nextPlayable(session::index(), dir);
      if (beside < 0) say(dir > 0 ? "This is the end of the project." : "This is the start of the project.", 1.5f);
      else if (enterClip(beside, dir > 0)) scrubbed = true;
      g_playing = false;
    }
  }
  if (scrubbed) g_playing = false; // moving the playhead pauses
  if (!g_playing) dropDissolve();
  if (g_playing) {
    const int i = session::index();
    const film::Warp warp = warpOf(i);
    const float cross = crossAfter(i), was = g_t;
    const double film = warp.filmAt(g_t) + game::tickWallDt(), ends = warp.length() - cross;
    g_t = float(warp.clipAt(film));
    if (film >= ends) {
      // On to the next clip of the project without a pause (every clip is
      // staged already), carrying the overshoot; or stop at the end. For a
      // crossfade this one's last picture is taken first, a few frames.
      const int next = nextPlayable(i, +1);
      if (next >= 0 && cross > 0.f && !pictureHeld()) {
        g_t = was;
      } else if (next >= 0 && enterClip(next, true)) {
        g_t = float(warpOf(next).clipAt(film - ends));
        g_playing = true;
        if (g_dissolve.state == Dissolve::Ready) {
          g_dissolve.state = Dissolve::Over;
          g_dissolve.into = session::pclip()->id;
        }
      } else {
        g_t = session::end();
        g_playing = false;
        dropDissolve();
      }
    }
  } else if (scrubbed) {
    // Scrubbing past either end of a recording carries on into its neighbour.
    // The trimmed parts can be scrubbed, so a start or end can be moved back out.
    if (g_t < session::first() - 1e-3f) {
      int prev = nextPlayable(session::index(), -1);
      if (prev >= 0) enterClip(prev, false);
    } else if (session::clip() && g_t > session::clip()->duration() + 1e-3f) {
      int next = nextPlayable(session::index(), +1);
      if (next >= 0) enterClip(next, true);
    }
  }
  pc = session::pclip(); // maybe another clip now
  if (!pc || !session::clip()) { go(Screen::Main); return; }
  g_t = clampf(g_t, session::first(), session::clip()->duration());
  track(session::clip()->duration()); // another clip: all of it
  if (g_t != g_viewT || g_playing) g_view.follow(session::clip()->duration(), g_t, g_drag != Drag::None);
  g_viewT = g_t;

  // Keyframes: K / Y adds (or updates) one at the playhead; Delete / RS removes it.
  if (binds::pressed(Act::AddKeyframe) || hit("Add Key") || hit("Update Key")) keyframeHere();
  if (binds::pressed(Act::DeleteKeyframe) || hit("Delete Key")) deleteKeyHere();
  // Keys were added or removed: the rows hold references into them.
  rows = rowsFor(g_tab);
  n = int(rows.size());
  g_row = n ? std::min(g_row, n - 1) : 0;
  if (binds::pressed(Act::HideUI) || hit("Hide UI")) {
    g_hideUi = !g_hideUi;
    g_hideUiAt = vui::time();
  }
  if (binds::pressed(Act::HideCharacter)) {
    g_hidePlayer = !g_hidePlayer;
    say(g_hidePlayer ? "Player hidden." : "Player shown.", 1.5f);
  }
  if (binds::pressed(Act::GameCamera) && session::hasGameCamera()) {
    session::setGameCamera(!session::gameCamera());
    say(session::gameCamera() ? "Game camera." : "Free camera.", 1.5f);
  }
  if (binds::pressed(Act::Save)) {
    keepView();
    say(g_project.save() ? "Project saved." : "Couldn't save.");
  }

  // Show the scene. Paused: the user flies the camera (keys/mouse/sticks); a
  // scrub snaps it to the keyed camera at the new time first.
  bool fly = !g_playing;
  if (scrubbed && fly) {
    camtrack::Pose p;
    if (camtrack::evaluate(*pc, g_t, p)) {
      session::setCamera(p);
      pc->look = p.s;
    }
  }
  Settings &s = settingsHere();
  // The Roll row turns the camera by as much as it is moved: a mounted
  // camera's own roll comes from its target too, so the two aren't equal.
  // After a scrub, a pause or a change of keyframe, take the camera as it is.
  static float s_rollSeen = 0.f;
  static bool s_wasFly = false;
  if (fly) {
    if (scrubbed || !s_wasFly || g_rollOf != &s) {
      if (!keyHere()) {
        s.roll = g_CamRoll;
        s.fov = g_CamFOV;
      }
      s_rollSeen = s.roll;
    }
    g_CamFOV = s.fov;
    g_CamRoll = basis::wrap180(g_CamRoll + s.roll - s_rollSeen);
    s_rollSeen = s.roll;
  }
  s_wasFly = fly;
  g_rollOf = &s;
  if (g_autoFocus) {
    Vector3 cp;
    float p, y;
    session::cameraState(cp, p, y);
    s.focusDistance = camtrack::distanceTo(keyHere() ? keyHere()->target : g_newTarget, g_t, cp);
  }
  // Starting to follow a target (from Free, or a new target): the camera
  // moves close behind it first, then rides along from there.
  if (pc->keys.empty() && g_lastMode == CamMode::Mounted && g_newMode != g_lastMode && fly)
    g_CamRoll = s.roll = s_rollSeen = 0.f; // off the car: level again
  if (pc->keys.empty() && g_newMode != CamMode::Free && (g_newMode != g_lastMode || g_newTarget != g_lastTarget))
    placeNear(g_newTarget);
  g_lastMode = g_newMode;
  g_lastTarget = g_newTarget;
  // No keyframes yet: the mode and target in the menu apply straight away.
  session::setLive(pc->keys.empty() ? g_newMode : CamMode::Free, g_newTarget);
  const float rollWas = g_CamRoll;
  session::setInput(g_editCam); // held still unless the camera is being edited
  if (g_playing) setMoveLight(false);
  if (g_moveLight && g_tab == 2 && g_light < int(pc->lights.size())) {
    if (const camtrack::LightMark *m = lightMark(g_light))
      camtrack::flyLight(pc->lights[size_t(g_light)], *m, FreeCam_ReadFlight(), g_t, viewNow());
  }
  camtrack::showLamp(g_tab == 2 && !g_playing && !g_hideUi && !g_wantPicture ? g_light : -1);
  camtrack::Pose pose = session::show(g_t, g_playing, fly);
  if (g_playing) {
    float in = 0, out = 0;
    fadesOf(session::index(), in, out);
    const film::Warp warp = warpOf(session::index());
    const int before = nextPlayable(session::index(), -1);
    if (g_dissolve.state == Dissolve::Over && before >= 0) in = crossAfter(before); // comes up as the last one goes
    const float gain = film::fadeGain(warp.filmAt(g_t), warp.length(), in, out);
    sound::play(pc->path, g_t, film::speedAt(*pc, g_t), pc->volume * gain, stationFor(*pc) ? radio::soundFor(pc->path, pc->radio) : "",
                pc->radioVolume * gain);
  }
  else sound::stop();
  if (!fly && pc->keys.empty()) effects::apply(s, session::camHandle()); // no keys to blend: the menu's look
  if (fly) {
    // Free-cam input changes FOV and roll: keep them in the settings being edited.
    s.fov = g_CamFOV;
    if (fabsf(g_CamRoll - rollWas) > 1e-3f) s.roll = basis::wrap180(s.roll + g_CamRoll - rollWas);
    s_rollSeen = s.roll;
    // Effects follow the edited settings, not the keyed blend, while flying.
    effects::apply(s, session::camHandle());
  }
  g_lastPose = pose;
  session::setHidePlayer(g_hidePlayer);
  // A clip recorded before clips had pictures gets one here, once it has stood
  // still for a second (or been played for one).
  static std::string s_openClip;
  static double s_openAt = 0;
  if (s_openClip != pc->path) {
    s_openClip = pc->path;
    s_openAt = game::now();
  }
  if (game::now() - s_openAt > 1.0 && !g_editCam && !g_moveLight && g_dissolve.state == Dissolve::None && !thumbs::stamp(pc->path)) {
    g_wantPicture = true; // the guide goes first
    if (g_guideDown > 3) {
      g_wantPicture = false;
      s_openAt = game::now() + 5.0; // not again at once if it fails
      thumbs::ask(pc->path);
    }
  } else {
    g_wantPicture = false;
  }
  // To judge the blur while it plays, without setting it in the clip.
  if (g_playing && g_blurPreview) nat::camMotionBlur(session::camHandle(), fmaxf(pose.s.shutter, 0.5f));

  // ---- Draw ----
  drawFades();
  drawGuides(s);
  if (g_hideUi) {
    // A reminder for two seconds, then nothing on screen but the picture.
    if (vui::time() - g_hideUiAt < 2.f) hintsBar({{"Show UI", g(Act::HideUI)}}, true);
    return;
  }
  if (g_tab == 2) drawLightMarks();
  drawPanel(rows);
  const float px = kPx, py = kPy, pw = kPw;
  if (!g_message.empty() && game::now() < g_messageUntil) { // beside the panel, on ink so it reads over the scene
    std::string m = fit(g_message, Font::Regular, 22.f, W() - px - pw - 140.f);
    rect(px + pw + 20.f, py, measure(m, Font::Regular, 22.f) + 32.f, 44.f, withAlpha(col::Ink, 0.8f), 4.f);
    text(m, px + pw + 36.f, py + 8.f, Font::Regular, 22.f, col::Warning);
  }

  drawTimeline();
  std::vector<std::pair<std::string, std::string>> hints;
  if (g_editCam || g_moveLight) {
    hints = {{"Done", padConnected() ? "B" : keyOf(g_editCam ? Act::EditCamera : Act::MoveLight)}};
    if (g_editCam) hints.push_back({keyHere() ? "Update Key" : "Add Key", g(Act::AddKeyframe)});
    if (!padConnected()) hints.push_back({"Speed", tr("Wheel", "key")}); // with a controller, their rows
    if (!padConnected() && g_editCam) hints.push_back({"Zoom", g(Act::ZoomOut, Act::ZoomIn)});
    hints.insert(hints.end(), {{"Roll", g(Act::RollLeft, Act::RollRight)},
                               {"Look", padConnected() ? std::string("R") : tr("Mouse", "key") + " / " + turnKeys()},
                               {"Down / Up", g(Act::Down, Act::Up)},
                               {"Move", padConnected() ? "L" : moveKeys()}});
  } else {
    hints = {{"Back", g("Esc", "B")}, {"Hide UI", g(Act::HideUI)}};
    if (!g_undo.empty()) hints.push_back({"Undo", binds::hasPad(Act::Undo) ? g(Act::Undo) : keyOf(Act::Undo)});
    if (keyHere()) hints.push_back({"Delete Key", g(Act::DeleteKeyframe)});
    hints.push_back({keyHere() ? "Update Key" : "Add Key", g(Act::AddKeyframe)});
    hints.push_back({g_playing ? "Pause" : "Play", g(Act::Play)});
    hints.push_back({"Scrub", g(Act::ScrubBack, Act::ScrubForward)});
    hints.push_back({"Jump", g(Act::ClipStart, Act::ClipEnd)});
    if (g_tab == 2 && !pc->lights.empty() && (!padConnected() || binds::hasPad(Act::MoveLight))) hints.push_back({"Move Light", g(Act::MoveLight)});
    if (!padConnected() || binds::hasPad(Act::EditCamera)) hints.push_back({"Edit Camera", g(Act::EditCamera)}); // with a controller, A on the first row
  }
  hintsBar(hints, true);

  if (g_editCam) {
    if (back()) setEditCamera(false);
  } else if (g_moveLight) {
    if (back()) setMoveLight(false); // first out of the camera, then out of the project
  } else if (back()) {
    g_playing = false;
    sound::stop();
    confirm(trf("Exit \"{name}\" and go back to the main menu? Your changes will be saved.", {{"name", g_project.name}}), [] {
      keepView();
      g_project.save();
      takeProjectPicture();
      session::close();
      go(Screen::Main);
    });
  }
}

} // namespace

void init() {
  g_export.format = exporter::Format(paths::iniInt("ExportFormat", 0));
  g_musicOn = paths::iniInt("MenuMusic", 1) == 1;
  if (int(g_export.format) < 0 || int(g_export.format) >= int(exporter::Format::Count)) g_export.format = exporter::Format::Mp4H264;
}

bool isOpen() { return g_open; }

void open() {
  g_radioNotes.clear(); // there may be new clips
  if (g_open) return;
  if (recorder::recording()) recorder::stop();
  g_open = true;
  // Until the editor closes, exports and loading included: the game gets no
  // keys, and Esc and Start can't open its pause menu.
  input::setStandingBlock(input::kBlockKeys | input::kBlockMouse | input::kBlockPad | input::kBlockMenu);
  g_openedAt = vui::time();
  g_ptr = Pointer{};
  g_drag = Drag::None;
  g_editCam = g_moveLight = false;
  playervis::begin();
  capture::install();       // the Present hook names the screen images the HUD draws into
  hudhide::setHidden(true); // the game's interface draws are skipped while the editor is open
  game::log("%s", hudhide::status().c_str());
  g_saved.hour = nat::clockHours();
  g_saved.minute = nat::clockMinutes();
  g_saved.weather = nat::weather();
  g_saved.stream = g_StreamAroundCamera;
  g_saved.follow = g_FollowMode;
  g_saved.speed = g_CamSpeed;
  g_saved.fov = g_CamFOV;
  g_saved.roll = g_CamRoll;
  g_saved.menuOpen = g_MenuOpen;
  g_saved.worldScale = g_WorldTimeScale;
  g_CamSpeed = (float)paths::iniFloat("EditorCameraSpeed", 0.15f); // slow and steady for framing shots
  updates::start();
  g_MenuOpen = true; // the free camera leaves arrows, Q/E, bumpers and triggers to the editor
  refreshClips();
  go(Screen::Main);
}

void close() {
  if (!g_open) return;
  setGuide(false);
  if (session::isOpen()) {
    keepView();
    g_project.save();
    session::close();
  }
  if (g_FreeCamActive) DestroyFreeCamera();
  g_WorldTimeScale = g_saved.worldScale;
  nat::timeScale(1.0f);
  session::restoreWorld();
  nat::setClock(g_saved.hour, g_saved.minute, 0);
  if (g_saved.weather) MISC::SET_WEATHER_TYPE(g_saved.weather, TRUE, TRUE, FALSE, 0.0f, 2, FALSE);
  MISC::CLEAR_WEATHER_TYPE_PERSIST(); // back to the weather cycle
  g_StreamAroundCamera = g_saved.stream;
  g_FollowMode = g_saved.follow;
  paths::iniSet("EditorCameraSpeed", std::to_string(g_CamSpeed));
  g_CamSpeed = g_saved.speed;
  session::setHidePlayer(false);
  g_hidePlayer = false;
  playervis::show(game::playerPed());
  scriptWait(0);
  scriptWait(0);
  playervis::logState("editor closed");
  g_CamFOV = g_saved.fov;
  g_CamRoll = g_saved.roll;
  g_MenuOpen = g_saved.menuOpen;
  hudhide::setHidden(false);
  game::log("%s", hudhide::status().c_str());
  g_open = false;
  dropDissolve();
  for (const char *n : {"\\crossfade1.jpg", "\\crossfade2.jpg"}) DeleteFileA((paths::sub("Temp") + n).c_str());
  input::setStandingBlock(0);
  music::stop();
  sound::muteGame(false);
  paths::iniSet("ExportFormat", std::to_string(int(g_export.format)));
}

void tick() {
  if (!g_open) return;
  thumbs::tick();
  static const bool s_mute = paths::iniInt("MuteGameInEditor", 1) == 1;
  if (s_mute) sound::muteGame(true);
  // Music in the menus; not over a project, where the clip is heard.
  static const float s_music = float(paths::iniInt("MenuMusicVolume", 40)) / 100.f;
  if (g_musicOn && !session::isOpen() && g_screen != Screen::Project && g_screen != Screen::Busy) music::play(s_music);
  else music::stop();
  actions::blockThisFrame(); // the game's own controls, whichever way the pad is read
  static const bool s_photoFlag = paths::iniInt("PhotoModeFlag", 1) == 1;
  nat::hideHudThisFrame(s_photoFlag);
  if (g_screen != Screen::Project && g_screen != Screen::Busy && !session::isOpen()) parkWorld();
  else if (session::isOpen() && session::pclip()) {
    // A clip is a recorded moment, not a live world: paused, everything holds
    // still (traffic, people, physics, water, particles); playing, the world
    // runs at the clip's speed. The free camera runs on wall-clock time.
    float sp = fminf(1.f, film::speedAt(*session::pclip(), g_t));
    // Scrubbing while paused: people only take a new place and pose when the
    // game animates them, which it doesn't at time scale 0 (cars, with no
    // skeleton, moved; everyone else stayed put). A few frames at a crawl
    // after each move of the playhead let them catch up; actors' velocity is
    // zero while paused, so nothing drifts.
    static float s_lastT = -1.f;
    static int s_settle = 0;
    if (!g_playing && g_t != s_lastT) s_settle = 4;
    s_lastT = g_t;
    if (g_playing) holdWorld(sp);
    else if (s_settle > 0) {
      --s_settle;
      holdWorld(0.25f);
    } else holdWorld(0.f);
  } else holdWorld(1.f);

  binds::flying(g_screen == Screen::Project && (g_editCam || g_moveLight));

  // The pointer. It hides while the keys or pad are used, until the mouse moves.
  const bool editing = g_screen == Screen::Project && (g_editCam || g_moveLight || g_hideUi);
  g_ptr.on = !editing && g_screen != Screen::Busy;
  input::cursorFrame(g_ptr.on);
  g_ptr.moved = g_ptr.on && input::cursorMoved();
  g_ptr.pressed = g_ptr.on && input::mousePressed(input::kLeft);
  g_ptr.down = g_ptr.on && (g_ptr.pressed || input::mouseDown(input::kLeft));
  if (g_ptr.moved || g_ptr.pressed) g_ptr.seen = true;
  else if (input::padDown(DUp | DDown | DLeft | DRight | A | B | X | Y)) g_ptr.seen = false;
  input::cursorPos(g_ptr.x, g_ptr.y);
  g_ptr.x *= W();
  g_ptr.y *= H();
  g_hit = std::move(g_hitNext);
  g_hitNext.clear();

  vui::beginFrame();
  switch (g_screen) {
  case Screen::Main: screenMain(); break;
  case Screen::NewName: screenNewName(); break;
  case Screen::NewClips: screenNewClips(); break;
  case Screen::AddClips: screenAddClips(); break;
  case Screen::LoadProject: screenLoad(); break;
  case Screen::Clips: screenClips(); break;
  case Screen::Project: screenProject(); break;
  case Screen::Confirm: screenConfirm(); break;
  case Screen::Busy: break;
  }
  drawPointer();
  vui::endFrame();
  setGuide(guideWanted());
  if (g_screen == Screen::Busy) doExport(); // blocks; draws its own frames
  else if (g_getRadio) {
    const ProjectClip *pc = g_screen == Screen::Project && session::isOpen() ? session::pclip() : nullptr;
    if (pc && session::clip()) {
      std::string why;
      const bool ok = fetchRadio(*pc, session::clip()->duration(), why);
      say(ok ? "The clip has its radio." : why.empty() ? "Cancelled." : why, ok ? 2.f : 6.f);
    }
  }
  g_getRadio = false;
}

} // namespace ve::editor
