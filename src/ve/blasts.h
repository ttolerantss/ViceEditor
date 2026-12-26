// ViceEditor - explosions while recording.
//
// No native tells what blew up, where and how big, so the game's own list of live
// explosions is read once per game frame. Each one becomes a kEvExplosion event.
// Nothing plays them back yet: they are kept so that clips recorded now have them.
#pragma once
#include "clip.h"
#include "nat.h"

#include <cmath>

namespace ve::blasts {

struct Blast {
  uint32_t type = 0;            // the game's explosion type, 0..67
  float pos[3] = {0, 0, 0};
  float dir[3] = {0, 0, 0};     // directed ones (steam, flame, hydrant)
  float scale = 1;              // the size asked for
  float depth = 0;              // under water: how deep (m)
  uint32_t effect = 0;          // an effect other than the type's own (0: its own)
  bool air = false, unseen = false, directed = false;
  uint64_t owner = 0, what = 0, on = 0; // game objects: who did it, what blew up, what it is attached to
};

constexpr uint16_t kNobody = 0xFFFF;
constexpr uint8_t kLayout = 1; // of the event's values
enum Flags : uint8_t { kAir = 1, kUnseen = 2, kDirected = 4, kInWater = 8, kAttached = 16 };

// A direction in 30 bits.
inline uint32_t packDir(const float d[3]) {
  uint32_t u = 0;
  for (int i = 0; i < 3; ++i) {
    const float v = d[i] >= -1.f ? (d[i] <= 1.f ? d[i] : 1.f) : -1.f; // not a number: -1
    u |= uint32_t(lrintf((v + 1.f) * 511.f)) << (i * 10);
  }
  return u;
}
inline void unpackDir(uint32_t u, float d[3]) {
  for (int i = 0; i < 3; ++i) d[i] = float((u >> (i * 10)) & 1023u) / 511.f - 1.f;
}

// `what` and `owner`: ids in the clip, or kNobody.
inline ClipEvent toEvent(const Blast &b, float t, uint16_t what, uint16_t owner) {
  ClipEvent e;
  e.t = t;
  e.entity = what;
  e.kind = kEvExplosion;
  const bool wet = b.depth > 0.f;
  e.flags = uint8_t((b.air ? kAir : 0) | (b.unseen ? kUnseen : 0) | (b.directed ? kDirected : 0) | (wet ? kInWater : 0) | (b.on ? kAttached : 0));
  for (int i = 0; i < 3; ++i) e.v[i] = b.pos[i];
  e.v[3] = b.scale;
  setEvBits(e, 4, (b.type & 0xFFu) | uint32_t(kLayout) << 8 | uint32_t(owner) << 16);
  setEvBits(e, 5, b.effect);
  if (b.directed) setEvBits(e, 6, packDir(b.dir));
  else e.v[6] = b.depth;
  return e;
}

void start();                             // a recording starts: what is burning already isn't new
int poll(Blast *out, int most);           // those that went off since the last call
uint64_t objectOf(const Entity &e);       // the game object behind a handle, 0 if none

} // namespace ve::blasts
