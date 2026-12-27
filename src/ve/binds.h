// ViceEditor - keys and controller buttons, set by name in ViceEditor.ini.
//
//   KeyPlay=P              one key
//   KeyClipStart=[, Home   either of two
//   KeyUndo=Ctrl+Z         with Ctrl, Shift or Alt held
//   PadClipStart=LT+LB     controller buttons held together, the last one pressed last
//   KeyPlay=None           off; a blank or unreadable value is the default
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace ve::binds {

enum class Act {
  Record, OpenEditor,
  EditCamera, MoveLight, Play, ScrubBack, ScrubForward, ScrubFine, ClipStart, ClipEnd, PrevKeyframe, NextKeyframe,
  AddKeyframe, DeleteKeyframe, PrevTab, NextTab, Undo, Redo, HideUI, HideCharacter, GameCamera, Save, Split, Copy, Paste,
  Forward, Back, Left, Right, Up, Down, TurnLeft, TurnRight, TurnUp, TurnDown, RollLeft, RollRight,
  Fast, Slow, ZoomIn, ZoomOut,
  CreateProject, Delete, Rename, Music,
  Count
};

struct Def {
  Act act;
  const char *keySetting, *key; // null: no such setting
  const char *padSetting, *pad;
  int where; // 0 in the game, 1 the project screen, 2 the menus: two actions can share a key across these
  const char *what;
};
const Def *defs(); // Act::Count of them, in order

void init();     // reads ViceEditor.ini
void newFrame(); // once per frame, after input::beginFrame

// While the camera is flown, its keys and buttons are its own. What shares one
// (Q, E and the bumpers for the tabs, the triggers for scrubbing) waits until it
// isn't, and Ctrl+K is K with the camera going down, not a split.
void flying(bool on);
bool flying();
bool flightKey(int vk); // flying, and this key moves the camera
float amount(Act a);    // how far it is held, 0..1: a trigger by its travel, all else 0 or 1

bool pressed(Act a); // went down this frame, key or pad
bool down(Act a);    // held, key or pad
bool keyPressed(Act a);
bool keyDown(Act a);
bool padDown(Act a);
bool hasPad(Act a);
std::string keyLabel(Act a); // as the prompts show it ("Del", "Ctrl Z"); "-" when off
std::string padLabel(Act a); // ("LT+LB")
// The combination for a prompt of the game's own: the action whose picture is the
// last button (0: that button has none), and the buttons held before it ("RB").
uint32_t padPrompt(Act a, std::string &before);

// Reading names, for init and the tests.
struct Key { int vk = 0; unsigned mods = 0; }; // mods: 1 Ctrl, 2 Shift, 4 Alt
struct PadCombo { uint32_t bits = 0, last = 0; };
bool parseKeys(const std::string &text, std::vector<Key> &out); // false: a name it doesn't know
bool parsePad(const std::string &text, PadCombo &out);

} // namespace ve::binds
