// ViceEditor - showing the player's character again for certain.
//
// SET_ENTITY_VISIBLE on the player isn't a switch on 1.0.2.1. Each hide is
// filed under the game script that happens to be running at the time (natives
// run inside whichever one VISE ticks in), and the player stays hidden until
// every entry is gone. Showing them from under another script removes nothing,
// which left the player invisible after the editor closed.
//
// Read from the executable (offline, 12-21):
//   0x051CCAF0(ped)              the player's record (null for any other ped)
//   record + 0x10                hide lists; list 3 is SET_ENTITY_VISIBLE's
//   list n: at + 8 + n * 16      u32 groups, +8 table of 0x90-byte groups:
//                                16 control bytes (0x80 = empty), 16 keys
//   key                          u32 script, u32 reason (0x48391B87 = the native)
//   0x019D0A70(lists, n, key)    removes one entry
#pragma once
#include "types.h"

namespace ve::playervis {

void begin();                   // editor opens: note the hides that aren't ours
void hide(const Entity &player);
void show(const Entity &player); // takes back every hide added since begin()
void logState(const char *when); // visible or not, and what still hides them

} // namespace ve::playervis
