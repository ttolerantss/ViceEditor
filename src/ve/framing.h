// ViceEditor - the Aspect Ratio guide: the bars drawn over the preview.
//
// 0 was "16:9" and what every project started with, so a wider screen showed black
// bars nobody had asked for. It is "Full Screen" now, with no bars whatever the
// screen's shape, for old projects too; 16:9 has a number of its own.
#pragma once
#include <cmath>

namespace ve::framing {

struct Frame { int id; const char *name; float ratio; }; // ratio 0: the screen's own
constexpr Frame kFrames[] = { // in the menu's order; the ids are in project files
    {0, "Full Screen", 0.f}, {8, "16:9", 16.f / 9.f}, {1, "1.85:1", 1.85f}, {2, "2:1", 2.f},      {3, "2.35:1", 2.35f},
    {4, "4:3", 4.f / 3.f},   {5, "1:1", 1.f},         {6, "4:5", 0.8f},     {7, "9:16", 9.f / 16.f}};
constexpr int kCount = int(sizeof(kFrames) / sizeof(kFrames[0]));

inline int indexOf(int id) {
  for (int i = 0; i < kCount; ++i)
    if (kFrames[i].id == id) return i;
  return 0;
}
inline const Frame &frameOf(int id) { return kFrames[indexOf(id)]; }
inline int step(int id, int d) { return kFrames[((indexOf(id) + d) % kCount + kCount) % kCount].id; }

// The part of a w x h screen inside the bars.
struct Box { float x, y, w, h; };
inline Box inside(int id, float w, float h) {
  const float r = frameOf(id).ratio, screen = w / h;
  Box b{0.f, 0.f, w, h};
  if (r <= 0.f || std::fabs(r - screen) <= 0.01f) return b;
  if (r > screen) { b.h = w / r; b.y = (h - b.h) * 0.5f; }
  else { b.w = h * r; b.x = (w - b.w) * 0.5f; }
  return b;
}

} // namespace ve::framing
