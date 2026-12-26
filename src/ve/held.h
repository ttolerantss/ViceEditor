// ViceEditor - sliders that speed up while left or right is held.
#pragma once

namespace ve::held {

// How many more steps to take on top of the usual one. `heldFor` seconds held so
// far, `gap` seconds since the last step, `unit` how much of the slider one step
// is (0..1). A tap, and the first half second, move one step at a time; then it
// picks up until a whole slider takes a little over two seconds from the start.
inline int extra(float heldFor, float gap, float unit) {
  const float after = heldFor - 0.5f;
  if (after <= 0.f || unit <= 1e-6f) return 0;
  const float rate = after * 0.6f < 0.8f ? after * 0.6f : 0.8f; // sliders a second
  if (gap > 0.25f) gap = 0.25f;
  const int n = int(rate * gap / unit) - 1;
  return n > 0 ? n : 0;
}

} // namespace ve::held
