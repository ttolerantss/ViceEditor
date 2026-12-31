// ViceEditor - keys and controller buttons (see binds.h).
#include "binds.h"
#include "game.h"
#include "input.h"
#include "paths.h"

#include <windows.h>

#include <cctype>
#include <cstdlib>

namespace ve::binds {
namespace {

const Def kDefs[] = {
#ifdef _WIN32
    {Act::Record, "RecordKey", "F5", "RecordPadCombo", "RB+DPadRight", 0, "Start / stop recording (on a controller, hold it)"},
    {Act::OpenEditor, "EditorKey", "None", nullptr, nullptr, 0, "Open the editor without the pause menu"},
#else // F5 is the wardrobe of Villain Wear, which comes with PengVIn: a mod's hotkey never reaches the others
    {Act::Record, "RecordKey", "F12", "RecordPadCombo", "RB+DPadRight", 0, "Start / stop recording (on a controller, hold it)"},
    // VISE's own Linux core has no row on the pause menu.
    {Act::OpenEditor, "EditorKey", "F6", nullptr, nullptr, 0, "Open the editor"},
#endif
    {Act::EditCamera, "KeyEditCamera", "F", "PadEditCamera", "None", 1, "Edit Camera on / off (a controller also has A on the first Camera row)"},
    {Act::MoveLight, "KeyMoveLight", "L", "PadMoveLight", "None", 1, "Move Light on / off (a controller also has A on the first Lighting row)"},
    {Act::Play, "KeyPlay", "P", "PadPlay", "X", 1, "Play / pause"},
    {Act::ScrubBack, "KeyScrubBack", "Z", "PadScrubBack", "LT", 1, "Scrub back"},
    {Act::ScrubForward, "KeyScrubForward", "C", "PadScrubForward", "RT", 1, "Scrub forward"},
    {Act::ScrubFine, "KeyScrubFine", "Shift", nullptr, nullptr, 1, "Held while scrubbing: single frames"},
    {Act::ClipStart, "KeyClipStart", "[, Home", "PadClipStart", "LT+LB", 1, "Jump back: keyframe, clip start, previous clip"},
    {Act::ClipEnd, "KeyClipEnd", "], End", "PadClipEnd", "RT+RB", 1, "Jump on: keyframe, clip end, next clip"},
    {Act::PrevKeyframe, "KeyPrevKeyframe", "PageUp", "PadPrevKeyframe", "None", 1, "Go to the previous keyframe"},
    {Act::NextKeyframe, "KeyNextKeyframe", "PageDown", "PadNextKeyframe", "None", 1, "Go to the next keyframe"},
    {Act::AddKeyframe, "KeyAddKeyframe", "K", "PadAddKeyframe", "Y", 1, "Add or update a keyframe"},
    {Act::DeleteKeyframe, "KeyDeleteKeyframe", "Delete", "PadDeleteKeyframe", "R3", 1, "Delete the keyframe"},
    {Act::PrevTab, "KeyPrevTab", "Q", "PadPrevTab", "LB", 1, "Previous tab"},
    {Act::NextTab, "KeyNextTab", "E", "PadNextTab", "RB", 1, "Next tab"},
    {Act::Undo, "KeyUndo", "Ctrl+Z", "PadUndo", "None", 1, "Undo"},
    {Act::Redo, "KeyRedo", "Ctrl+Y, Ctrl+Shift+Z", "PadRedo", "None", 1, "Redo"},
    {Act::HideUI, "KeyHideUI", "H", "PadHideUI", "L3", 1, "Hide / show the interface"},
    {Act::HideCharacter, "KeyHideCharacter", "J", "PadHideCharacter", "None", 1, "Hide / show your character"},
    {Act::GameCamera, "KeyGameCamera", "G", "PadGameCamera", "None", 1, "The camera as it was in the game / free camera"},
    {Act::Save, "KeySave", "O", "PadSave", "None", 1, "Save the project"},
    {Act::Split, "KeySplit", "Ctrl+K", "PadSplit", "None", 1, "Split the clip at the playhead"},
    {Act::Copy, "KeyCopy", "Ctrl+C", "PadCopy", "None", 1, "Copy the keyframe at the playhead, or with none there, the look"},
    {Act::Paste, "KeyPaste", "Ctrl+V", "PadPaste", "None", 1, "Paste what was copied"},
    {Act::Forward, "KeyMoveForward", "W", nullptr, nullptr, 1, "Fly forward"},
    {Act::Back, "KeyMoveBack", "S", nullptr, nullptr, 1, "Fly back"},
    {Act::Left, "KeyMoveLeft", "A", nullptr, nullptr, 1, "Fly left"},
    {Act::Right, "KeyMoveRight", "D", nullptr, nullptr, 1, "Fly right"},
    {Act::Up, "KeyMoveUp", "Space", "PadMoveUp", "RT", 1, "Fly up"},
    {Act::Down, "KeyMoveDown", "Ctrl", "PadMoveDown", "LT", 1, "Fly down"},
    {Act::TurnLeft, "KeyTurnLeft", "Left", nullptr, nullptr, 1, "Turn the camera left"},
    {Act::TurnRight, "KeyTurnRight", "Right", nullptr, nullptr, 1, "Turn the camera right"},
    {Act::TurnUp, "KeyTurnUp", "Up", nullptr, nullptr, 1, "Turn the camera up"},
    {Act::TurnDown, "KeyTurnDown", "Down", nullptr, nullptr, 1, "Turn the camera down"},
    {Act::RollLeft, "KeyRollLeft", "Q", "PadRollLeft", "LB", 1, "Roll the camera left"},
    {Act::RollRight, "KeyRollRight", "E", "PadRollRight", "RB", 1, "Roll the camera right"},
    {Act::Fast, "KeyMoveFast", "Shift", nullptr, nullptr, 1, "Held: fly faster"},
    {Act::Slow, "KeyMoveSlow", "Alt", nullptr, nullptr, 1, "Held: fly slower"},
    {Act::ZoomIn, "KeyZoomIn", "Equals, NumPlus", nullptr, nullptr, 1, "Zoom the camera in; with Edit Camera off, the timeline"},
    {Act::ZoomOut, "KeyZoomOut", "Minus, NumMinus", nullptr, nullptr, 1, "Zoom the camera out; with Edit Camera off, the timeline"},
    {Act::CreateProject, "KeyCreateProject", "Space", "PadCreateProject", "X", 2, "Clip selection: create the project"},
    {Act::Delete, "KeyDelete", "Delete", "PadDelete", "X", 2, "Clip and project lists: delete"},
    {Act::Rename, "KeyRename", "R", "PadRename", "Y", 2, "Clip list: rename"},
    {Act::Music, "KeyMusic", "M", "PadMusic", "Y", 2, "Main menu: music on / off"},
};
constexpr int kCount = int(Act::Count);
static_assert(sizeof(kDefs) / sizeof(kDefs[0]) == size_t(kCount), "one Def per Act");

struct Name { const char *name; int vk; const char *shown; }; // first name of a key: the one written out
const Name kKeys[] = {
    {"Ctrl", VK_CONTROL, "Ctrl"}, {"Control", VK_CONTROL, "Ctrl"}, {"Shift", VK_SHIFT, "Shift"},
    {"Alt", VK_MENU, "Alt"}, {"Space", VK_SPACE, "Space"}, {"Tab", VK_TAB, "Tab"},
    {"Enter", VK_RETURN, "Enter"}, {"Return", VK_RETURN, "Enter"}, {"Esc", VK_ESCAPE, "Esc"},
    {"Escape", VK_ESCAPE, "Esc"}, {"Backspace", VK_BACK, "Back"}, {"Delete", VK_DELETE, "Del"},
    {"Del", VK_DELETE, "Del"}, {"Insert", VK_INSERT, "Ins"}, {"Ins", VK_INSERT, "Ins"},
    {"Home", VK_HOME, "Home"}, {"End", VK_END, "End"}, {"PageUp", VK_PRIOR, "PgUp"},
    {"PgUp", VK_PRIOR, "PgUp"}, {"PageDown", VK_NEXT, "PgDn"}, {"PgDn", VK_NEXT, "PgDn"},
    {"Up", VK_UP, "Up"}, {"Down", VK_DOWN, "Down"}, {"Left", VK_LEFT, "Left"}, {"Right", VK_RIGHT, "Right"},
    {"CapsLock", VK_CAPITAL, "Caps"}, {"Pause", VK_PAUSE, "Pause"}, {"ScrollLock", VK_SCROLL, "ScrLk"},
    {"[", VK_OEM_4, "["}, {"LeftBracket", VK_OEM_4, "["}, {"]", VK_OEM_6, "]"}, {"RightBracket", VK_OEM_6, "]"},
    {";", VK_OEM_1, ";"}, {"Semicolon", VK_OEM_1, ";"}, {"'", VK_OEM_7, "'"}, {"Quote", VK_OEM_7, "'"},
    {",", VK_OEM_COMMA, ","}, {"Comma", VK_OEM_COMMA, ","}, {".", VK_OEM_PERIOD, "."}, {"Period", VK_OEM_PERIOD, "."},
    {"/", VK_OEM_2, "/"}, {"Slash", VK_OEM_2, "/"}, {"\\", VK_OEM_5, "\\"}, {"Backslash", VK_OEM_5, "\\"},
    {"`", VK_OEM_3, "`"}, {"Grave", VK_OEM_3, "`"}, {"-", VK_OEM_MINUS, "-"}, {"Minus", VK_OEM_MINUS, "-"},
    {"=", VK_OEM_PLUS, "="}, {"Equals", VK_OEM_PLUS, "="}, {"NumPlus", VK_ADD, "Num +"},
    {"NumMinus", VK_SUBTRACT, "Num -"}, {"NumMultiply", VK_MULTIPLY, "Num *"}, {"NumDivide", VK_DIVIDE, "Num /"},
    {"NumDecimal", VK_DECIMAL, "Num ."},
};
struct PadName { const char *name; uint32_t bit; const char *shown; uint32_t action; }; // action: INPUT_SCRIPT_*, which nothing in free roam reads
const PadName kPad[] = { // in the order a combo is read out
    {"View", 0x0020, "View", 0}, {"Menu", 0x0010, "Menu", 0},
    {"LT", 0x10000, "LT", 0x2B314A1E}, {"RT", 0x20000, "RT", 0x26E9CD17},
    {"LB", 0x0100, "LB", 0xE624C062}, {"RB", 0x0200, "RB", 0x91E9231C},
    {"L3", 0x0040, "L3", 0xAADDC975}, {"R3", 0x0080, "R3", 0xD04E9FE2},
    {"DPadUp", 0x0001, "D-pad Up", 0x0DC15ADD}, {"DPadDown", 0x0002, "D-pad Down", 0xB1DA5574},
    {"DPadLeft", 0x0004, "D-pad Left", 0x1AF81D9E}, {"DPadRight", 0x0008, "D-pad Right", 0x82A9B758},
    {"A", 0x1000, "A", 0x37933367}, {"B", 0x2000, "B", 0x22A3B800}, // RDOWN, RRIGHT
    {"X", 0x4000, "X", 0xA4DB0458}, {"Y", 0x8000, "Y", 0x771D6E13}, // RLEFT, RUP
};

std::vector<Key> g_keys[kCount];
PadCombo g_pads[kCount];
uint32_t g_pad = 0, g_padWas = 0;

// Lower case, without spaces ("D-pad Right" is "d-padright").
std::string squeeze(const std::string &s) {
  std::string o;
  for (char c : s)
    if (!isspace((unsigned char)c)) o.push_back(char(tolower((unsigned char)c)));
  return o;
}
std::string lower(const char *s) { return squeeze(s); }

std::vector<std::string> split(const std::string &s, char at) {
  std::vector<std::string> out(1);
  for (char c : s) {
    if (c == at) out.emplace_back();
    else out.back().push_back(c);
  }
  return out;
}

// A note after the value ("F5 ; my key") isn't part of it.
std::string withoutNote(const std::string &s) {
  for (size_t i = 1; i < s.size(); ++i)
    if (s[i] == ';' && isspace((unsigned char)s[i - 1]) && s.find_first_not_of(" \t") < i) return s.substr(0, i);
  return s;
}

// Older files hold numbers: a virtual-key code or XInput bits. A single digit is that key.
bool number(const std::string &s, long &n) {
  if (s.size() < 2 || !isdigit((unsigned char)s[0])) return false;
  char *end = nullptr;
  n = strtol(s.c_str(), &end, 0);
  return end && !*end;
}

int vkOf(const std::string &s) {
  if (s.size() == 1 && isalnum((unsigned char)s[0])) return toupper((unsigned char)s[0]);
  if (s.size() >= 2 && s[0] == 'f' && isdigit((unsigned char)s[1])) {
    int n = atoi(s.c_str() + 1);
    if (s == "f" + std::to_string(n) && n >= 1 && n <= 24) return VK_F1 + n - 1;
  }
  if (s.size() == 4 && s.compare(0, 3, "num") == 0 && isdigit((unsigned char)s[3])) return VK_NUMPAD0 + (s[3] - '0');
  for (const Name &k : kKeys)
    if (s == lower(k.name)) return k.vk;
  return 0;
}
unsigned modOf(int vk) { return vk == VK_CONTROL ? 1u : vk == VK_SHIFT ? 2u : vk == VK_MENU ? 4u : 0u; }

std::string shown(int vk) {
  if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) return std::string(1, char(vk));
  if (vk >= VK_F1 && vk <= VK_F24) return "F" + std::to_string(vk - VK_F1 + 1);
  if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return "Num " + std::to_string(vk - VK_NUMPAD0);
  for (const Name &k : kKeys)
    if (k.vk == vk) return k.shown;
  char b[64] = {0}; // a code from an older file
  GetKeyNameTextA(LONG(MapVirtualKeyA(UINT(vk), MAPVK_VK_TO_VSC) << 16), b, sizeof(b));
  return b[0] ? b : "Key " + std::to_string(vk);
}

unsigned modsHeld() {
  return (input::keyDown(VK_CONTROL) ? 1u : 0u) | (input::keyDown(VK_SHIFT) ? 2u : 0u) | (input::keyDown(VK_MENU) ? 4u : 0u);
}
bool vkPressed(int vk) {
  if (input::keyPressed(vk)) return true;
  // The hook is told which side's key it was, never the plain code.
  if (vk == VK_CONTROL) return input::keyPressed(VK_LCONTROL) || input::keyPressed(VK_RCONTROL);
  if (vk == VK_SHIFT) return input::keyPressed(VK_LSHIFT) || input::keyPressed(VK_RSHIFT);
  if (vk == VK_MENU) return input::keyPressed(VK_LMENU) || input::keyPressed(VK_RMENU);
  return false;
}
bool g_flying = false;
bool flight(int act) { return act >= int(Act::Forward) && act <= int(Act::ZoomOut); }
bool offInFlight(int act) { return g_flying && (act == int(Act::Split) || act == int(Act::Copy) || act == int(Act::Paste)); }
bool flightVk(int vk) {
  for (int i = int(Act::Forward); i <= int(Act::ZoomOut); ++i)
    for (const Key &k : g_keys[i])
      if (k.vk == vk && !k.mods) return true;
  return false;
}
bool flightBits(uint32_t bits) {
  for (int i = int(Act::Forward); i <= int(Act::ZoomOut); ++i)
    if (g_pads[i].bits & bits) return true;
  return false;
}
// Shift is finer scrubbing and faster flying at once, by design.
bool yields(int act) { return g_flying && !flight(act) && act != int(Act::ScrubFine) && kDefs[act].where == 1; }

bool keyOn(Act a, bool edge) {
  if (offInFlight(int(a))) return false;
  for (const Key &k : g_keys[int(a)]) {
    if (!(edge ? vkPressed(k.vk) : input::keyDown(k.vk))) continue;
    if (!k.mods && yields(int(a)) && flightVk(k.vk)) continue;
    unsigned held = modsHeld();
    if (k.mods) {
      if (held == k.mods) return true;
      continue;
    }
    // A plain key works whatever else is held (Ctrl flies down), but not as part of Ctrl+Z.
    bool taken = false;
    if (held)
      for (int i = 0; i < kCount; ++i)
        for (const Key &o : g_keys[i])
          if (o.mods && o.mods == held && o.vk == k.vk && !offInFlight(i)) taken = true;
    if (!taken) return true;
  }
  return false;
}
bool padOn(Act a, bool edge) {
  const PadCombo &p = g_pads[int(a)];
  if (!p.bits || (g_pad & p.bits) != p.bits) return false;
  if (yields(int(a)) && flightBits(p.bits)) return false;
  if (!edge) return true;
  if (g_padWas & p.last) return false;
  // LB alone isn't LT+LB.
  for (int i = 0; i < kCount; ++i) {
    const PadCombo &o = g_pads[i];
    if (kDefs[i].where == kDefs[int(a)].where && o.bits != p.bits && (o.bits & p.bits) == p.bits && (g_pad & o.bits) == o.bits)
      return false;
  }
  return true;
}

void warnShared() {
  for (int i = 0; i < kCount; ++i)
    for (int j = i + 1; j < kCount; ++j) {
      if (kDefs[i].where != kDefs[j].where || kDefs[i].where == 2) continue; // the menus are separate screens
      if (flight(i) != flight(j)) continue; // the camera's while it is flown, the other's when it isn't
      if (g_pads[i].bits && g_pads[i].bits == g_pads[j].bits)
        game::log("ViceEditor.ini: %s and %s are the same buttons", kDefs[i].padSetting, kDefs[j].padSetting);
      if (kDefs[i].act == Act::ScrubFine) continue; // Shift: finer scrubbing and faster flying, by design
      for (const Key &a : g_keys[i])
        for (const Key &b : g_keys[j])
          if (a.vk == b.vk && a.mods == b.mods)
            game::log("ViceEditor.ini: %s and %s are the same key", kDefs[i].keySetting, kDefs[j].keySetting);
    }
}

} // namespace

const Def *defs() { return kDefs; }

bool parseKeys(const std::string &text, std::vector<Key> &out) {
  out.clear();
  std::string s = squeeze(withoutNote(text));
  if (s.empty() || s == "none" || s == "0x0" || s == "0x00") return true;
  if (s == ",") { out.push_back({VK_OEM_COMMA, 0}); return true; }
  for (const std::string &one : split(s, ',')) {
    Key k;
    long n = 0;
    if (number(one, n)) {
      if (n < 1 || n > 255) return false;
      k.vk = int(n);
    } else {
      std::vector<std::string> parts = split(one, '+');
      for (size_t i = 0; i < parts.size(); ++i) {
        int vk = vkOf(parts[i]);
        if (!vk) return false;
        if (i + 1 == parts.size()) k.vk = vk;
        else if (modOf(vk)) k.mods |= modOf(vk);
        else return false; // only Ctrl, Shift and Alt can be held with a key
      }
      if (modOf(k.vk) && k.mods) return false; // "Ctrl+Shift" alone
    }
    out.push_back(k);
  }
  return true;
}

bool parsePad(const std::string &text, PadCombo &out) {
  out = {};
  std::string s = squeeze(withoutNote(text));
  if (s.empty() || s == "none" || s == "0") return true;
  long n = 0;
  if (number(s, n)) {
    if (n < 0 || n > 0xFFFF) return false;
    out.bits = uint32_t(n);
    for (const PadName &p : kPad)
      if (out.bits & p.bit) out.last = p.bit;
    return true;
  }
  for (std::string part : split(s, '+')) {
    std::string name;
    for (char c : part)
      if (c != '-') name.push_back(c);
    if (name == "ls") name = "l3";
    if (name == "rs") name = "r3";
    if (name == "start") name = "menu";
    if (name == "back") name = "view";
    uint32_t bit = 0;
    for (const PadName &p : kPad)
      if (name == lower(p.name)) bit = p.bit;
    if (!bit) { out = {}; return false; }
    out.bits |= bit;
    out.last = bit;
  }
  return true;
}

void init() {
  for (int i = 0; i < kCount; ++i) {
    const Def &d = kDefs[i];
    if (d.keySetting) {
      std::string v = paths::iniString(d.keySetting, "");
      if (squeeze(v).empty()) v = d.key;
      if (d.act == Act::OpenEditor && squeeze(v) == "0") v = "None"; // how it was turned off before
      if (!parseKeys(v, g_keys[i])) {
        game::log("ViceEditor.ini: %s=%s isn't a key; using %s", d.keySetting, v.c_str(), d.key);
        parseKeys(d.key, g_keys[i]);
      }
    }
    if (d.padSetting) {
      std::string v = paths::iniString(d.padSetting, "");
      if (squeeze(v).empty()) v = d.pad;
      if (!parsePad(v, g_pads[i])) {
        game::log("ViceEditor.ini: %s=%s isn't a button; using %s", d.padSetting, v.c_str(), d.pad);
        parsePad(d.pad, g_pads[i]);
      }
    }
  }
  warnShared();
}

void newFrame() {
  g_padWas = g_pad;
  const input::Pad &p = input::pad();
  g_pad = p.buttons | (p.lt > 0.5f ? 0x10000u : 0u) | (p.rt > 0.5f ? 0x20000u : 0u);
}

void flying(bool on) { g_flying = on; }
bool flying() { return g_flying; }
bool flightKey(int vk) { return g_flying && flightVk(vk); }
float amount(Act a) {
  if (keyDown(a)) return 1.f;
  const uint32_t bits = g_pads[int(a)].bits;
  if (bits != 0x10000 && bits != 0x20000) return padDown(a) ? 1.f : 0.f;
  const float v = bits == 0x10000 ? input::pad().lt : input::pad().rt, dead = 0.08f;
  return v <= dead ? 0.f : (v - dead) / (1.f - dead);
}
bool keyPressed(Act a) { return keyOn(a, true); }
bool keyDown(Act a) { return keyOn(a, false); }
bool padDown(Act a) { return padOn(a, false); }
bool down(Act a) { return keyOn(a, false) || padOn(a, false); }
bool pressed(Act a) { return keyOn(a, true) || padOn(a, true); }
bool hasPad(Act a) { return g_pads[int(a)].bits != 0; }

std::string keyLabel(Act a) {
  if (g_keys[int(a)].empty()) return "-";
  const Key &k = g_keys[int(a)].front();
  return std::string(k.mods & 1 ? "Ctrl " : "") + (k.mods & 2 ? "Shift " : "") + (k.mods & 4 ? "Alt " : "") + shown(k.vk);
}
std::string padLabel(Act a) {
  std::string s;
  for (const PadName &p : kPad)
    if (g_pads[int(a)].bits & p.bit) s += (s.empty() ? "" : "+") + std::string(p.shown);
  return s.empty() ? "-" : s;
}
uint32_t padPrompt(Act a, std::string &before) {
  before.clear();
  const PadCombo &c = g_pads[int(a)];
  uint32_t action = 0;
  for (const PadName &p : kPad) {
    if (p.bit == c.last) action = p.action;
    else if (c.bits & p.bit) before += (before.empty() ? "" : " + ") + std::string(p.shown);
  }
  return action;
}

} // namespace ve::binds
