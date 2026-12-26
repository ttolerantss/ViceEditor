// ViceEditor - keeping every one of the game's actions from the player while the
// editor is open.
//
// DISABLE_CONTROL_ACTION switches one action off for a frame. A list of 40 names
// wasn't enough (X still reached the car), and the runner has several ways to
// read a pad, so blocking those one by one wasn't either. The game keeps a table
// of all its actions; it is read once, and each of them is switched off.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace ve::actions {

void blockThisFrame(); // script thread, every frame

// The table: at +0x30 the number of groups, at +0x38 the groups. A group is 16
// tags (0x80 = free, else the low 7 bits of the hash) and 16 entries of 8 bytes
// that begin with the action's hash (read from 0x140B1B050). No objects with
// destructors here: the caller guards it.
constexpr size_t kGroup = 0x90;
inline int collect(const uint8_t *table, uint32_t *out, int most) {
  uint32_t groups;
  const uint8_t *at;
  memcpy(&groups, table + 0x30, 4);
  memcpy(&at, table + 0x38, 8);
  if (!at || !groups || groups > 4096 || (groups & (groups - 1))) return 0; // not the table we know
  int n = 0;
  for (uint32_t g = 0; g < groups; ++g, at += kGroup)
    for (int i = 0; i < 16; ++i) {
      if (at[i] & 0x80) continue;
      uint32_t hash;
      memcpy(&hash, at + 16 + i * 8, 4);
      if (!hash || (hash & 0x7F) != at[i]) return 0;
      if (n < most) out[n++] = hash;
    }
  return n;
}

} // namespace ve::actions
