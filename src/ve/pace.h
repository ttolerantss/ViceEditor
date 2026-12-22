// ViceEditor - moving the clip on in step with the game's own clock (export).
//
// Clothes, hair and straps are simulated by the game from how far people move
// and how much game time that takes. An exported frame takes several game
// frames: the clip used to jump on in the first, and the clock ran on through
// the others, about six times as much time as the frame stood for (Project 17:
// 0.21 s for 0.033 s). Now the clip moves on by what the game's clock did, and
// the clock all but stops while the picture is taken.
#pragma once

namespace ve::pace {

constexpr float kCrawl = 0.01f; // time scale while a frame is taken (at 0 nobody takes their pose)

struct Pace {
  float at = 0.f, goal = 0.f, want = 0.f;
  float wall = 0.05f;               // seconds a game frame takes, evened out
  double game = 0, clip = 0;        // game and clip seconds so far
  int ticks = 0;
  int burst = 0, waited = 0;        // game frames still to be given time; frames since

  void start(float t) { at = goal = t; want = 0.f; }
  void to(float t) {
    goal = t;
    want = goal - at;
    ticks = burst = waited = 0;
    if (want > 0.f) {
      clip += want;
      plan();
    }
  }
  bool arrived() const { return at >= goal; }
  // What is left, in as few game frames as real time allows.
  void plan() {
    burst = int((goal - at) / wall + 0.8f);
    if (burst < 1) burst = 1;
    run = (goal - at) / wall / float(burst);
    run = run < 0.002f ? 0.002f : (run > 1.f ? 1.f : run);
    waited = 0;
  }
  float run = 0.f;
  // The time scale for the next game frame: once each. The burst isn't repeated
  // until it had time to show, or a game that takes up a new scale a frame
  // late would get it twice.
  float scale() {
    if (!arrived()) {
      if (burst > 0) {
        --burst;
        return run;
      }
      if (++waited > 2) {
        plan();
        --burst;
        return run;
      }
    }
    const float slow = want > 0.f ? 0.03f * want / wall : kCrawl;
    return slow < 0.001f ? 0.001f : (slow > kCrawl ? kCrawl : slow);
  }
  // Each game frame: how long it was on the game's clock and on the wall.
  // Returns the clip time to show in it.
  float tick(float gameDt, float wallDt) {
    if (wallDt > 0.001f) wall += (wallDt - wall) * 0.2f;
    game += gameDt;
    if (arrived()) return at;
    at += gameDt;
    // Near enough, or a clock that doesn't run: there.
    if (goal - at < want * 0.25f || ++ticks >= 12) at = goal;
    return at;
  }
};

} // namespace ve::pace
