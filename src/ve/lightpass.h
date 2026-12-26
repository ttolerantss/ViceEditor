// ViceEditor - keeping the game's photo lights away from the replayed people.
//
// The moment Photo Studio's lights finish loading, the game also changes the
// animation settings of every animated character at once. Photo Studio does that
// to a paused world; in a replay the game crashed right after it (0.1.5, copying
// a pose that was not there). It has no part in the lighting, so it is skipped
// while the lights are ours, and so is its undoing.
#pragma once

namespace ve::lightpass {
// True once the pass can be skipped. False: the lights must not be started.
bool ready();
// The lights are (true) or are no longer (false) the editor's.
void ours(bool on);
} // namespace ve::lightpass
