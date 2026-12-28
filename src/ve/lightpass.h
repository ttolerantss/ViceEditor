// ViceEditor - Photo Studio's lights without photo mode.
//
// Asking for the lights puts the whole game in photo mode on the next frame: it
// pauses the game (and with it every script, so the editor stops too), changes
// everyone's animation, and some sixty places in the game act differently. The
// lights themselves need none of it: their list, presets and per-frame update
// never look at that mode. So the step that starts photo mode is replaced, for
// the editor's own request only, by the part of it that is about the lights.
#pragma once
#include <string>

#include "types.h"

namespace ve::lightpass {
// True once that step can be replaced. False: the lights must not be started.
bool ready();
// Ask the game for the lights (once ready() is true).
void start();
// The lights asked for are there, without photo mode.
bool live();
// All the lights hang on one object in the world, made where the first was added. The game never
// moves it, nor makes it again once it is gone, and then nothing is lit. Called each tick with a
// place near the lights (and the focus there): makes it again when it is gone or far off. True if it did.
bool keepHolder(const Vector3 &near_);
// The object is there but no lights were built for it: after a moment, has the game build them, as it does
// itself when a light is added. Called each tick; `off`: no light is on, so nothing is expected. True if it did.
bool mend(bool off);
std::string describe(); // the game's light manager as it is now, for the log
// The editor is done with them. Nothing to undo: photo mode never began.
void stop();
// The lamp the game draws in the world for the picked light. Not possible: false, the rest works.
bool lampReady();
void lamp(bool on);
unsigned lampFrames(); // frames it was asked for in, for the log

} // namespace ve::lightpass
