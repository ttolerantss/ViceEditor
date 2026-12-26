// ViceEditor - tests for a session in the game (see trials.h).
#include "trials.h"
#include "facetrack.h"
#include "game.h"
#include "input.h"
#include "nat.h"
#include "paths.h"
#include "posehook.h"
#include "recorder.h"
#include "vise.h"
#include "vui.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

const vise_host_api_v1 *viseHost();

namespace ve::trials {
namespace {

constexpr uint32_t joaat(const char *s) {
  uint32_t h = 0;
  for (; *s; ++s) { h += uint8_t(*s); h += h << 10; h ^= h >> 6; }
  h += h << 3; h ^= h >> 11; h += h << 15;
  return h;
}
static_assert(joaat("radius") == 0x4FBB9CF3u && joaat("facialTranslation") != 0, "the game's hash");

bool g_blastOn = false, g_faceOn = false;

bool chord(int vk) { return input::keyDown(VK_CONTROL) && input::keyDown(VK_SHIFT) && input::keyPressed(vk); }

void label(const std::string &s) {
  const float w = vui::measure(s, vui::Font::Bold, 28.f), x = vui::W() * 0.5f, y = 60.f;
  vui::rect(x - w * 0.5f - 20.f, y - 8.f, w + 40.f, 50.f, vui::withAlpha(vui::col::Ink, 0.8f), 4.f);
  vui::text(s, x, y, vui::Font::Bold, 28.f, vui::col::Text, vui::Center);
}

// ---- A blast without an explosion ----
// The grenade's effect on its own, ten meters ahead: as a one-off, then as one with a
// handle, then the same with the world held still for two seconds. No damage, no police.
constexpr uint32_t kPack = joaat("exp_core"), kGrenade = joaat("exp_grd_grenade"), kRadius = 0x4FBB9CF3u;
int g_blastStep = 0;
double g_blastAt = 0;
Vector3 g_blastPos;
int g_blastFx = 0;
bool g_blastSeen = false;

int startBlast(bool looped) {
  const Vector3 turn = game::vec(0, 0, 0);
  vh::invoke<void>(0x3DCB22ED5EF24F80ull, kPack);           // USE_PARTICLE_FX_ASSET, before each start
  vh::invoke<void>(0x0AD4C346F4CD486Bull, kRadius, 1.0f);   // the evolution the next start takes
  return vh::invoke<int>(looped ? 0x98DF1D7AC33CD18Cull : 0xAEF262DAD70A4BA1ull, kGrenade, g_blastPos, turn, 1.0f, FALSE, FALSE,
                         FALSE, TRUE, 0);
}

void endBlast(const char *why) {
  if (g_blastFx && nat::fxExists(g_blastFx)) nat::fxStop(g_blastFx);
  if (g_blastStep >= 4) nat::timeScale(1.f);
  g_blastFx = 0;
  g_blastStep = 0;
  game::log("test: blast: %s", why);
}

void blast() {
  const double now = game::now();
  if (g_blastStep == 0) {
    if (!chord('B')) return;
    const Entity me = game::playerPed();
    const Vector3 p = nat::coords(me);
    const float h = game::rotationDeg(me).z * game::kDeg2Rad;
    g_blastPos = game::vec(p.x - sinf(h) * 10.f, p.y + cosf(h) * 10.f, p.z - 0.9f);
    if (!nat::fxLoaded(kPack)) nat::fxRequest(kPack);
    game::log("test: blast: at %.1f %.1f %.1f, exp_core %s", g_blastPos.x, g_blastPos.y, g_blastPos.z,
              nat::fxLoaded(kPack) ? "loaded already" : "asked for");
    g_blastStep = 1;
    g_blastAt = now;
  }
  const double t = now - g_blastAt;
  auto next = [&] { ++g_blastStep; g_blastAt = now; };
  switch (g_blastStep) {
  case 1:
    label("Blast test: get ready, look ahead");
    if (t > 8.0 && !nat::fxLoaded(kPack)) return endBlast("exp_core never loaded");
    if (t < 2.0 || !nat::fxLoaded(kPack)) return;
    game::log("test: blast: 1, one-off: returned %d", startBlast(false));
    next();
    return;
  case 2:
    label("Blast test 1 of 3: one-off");
    if (t < 5.0) return;
    g_blastFx = startBlast(true);
    g_blastSeen = nat::fxExists(g_blastFx);
    game::log("test: blast: 2, with a handle: %d, exists %d", g_blastFx, g_blastSeen ? 1 : 0);
    next();
    return;
  case 3:
    label("Blast test 2 of 3: with a handle");
    if (g_blastSeen && !nat::fxExists(g_blastFx)) {
      game::log("test: blast: 2 ended by itself after %.2f s", t);
      g_blastSeen = false;
    }
    if (t < 6.0) return;
    if (g_blastFx && nat::fxExists(g_blastFx)) {
      game::log("test: blast: 2 still there after %.1f s; stopped", t);
      nat::fxStop(g_blastFx);
    }
    g_blastFx = startBlast(true);
    game::log("test: blast: 3, held still: %d, exists %d", g_blastFx, nat::fxExists(g_blastFx) ? 1 : 0);
    next();
    return;
  case 4: // a quarter of a second of it, then the world stands for two
    label("Blast test 3 of 3: it should freeze, then go on");
    nat::timeScale(t > 0.25 && t < 2.25 ? 0.f : 1.f);
    if (t < 6.0) return;
    game::log("test: blast: 3 %s after the hold", nat::fxExists(g_blastFx) ? "still there" : "gone");
    return endBlast("done");
  }
}

// ---- The face ----
// First only reading: the player and the two nearest people. Then the player's own
// face is written: every control at once in the cloth step, the same in the pose
// step, then one control after another in both, each with its number on screen.
using facetrack::Track;
struct Face {
  std::atomic<uint64_t> state{0};
  std::atomic_flag busy = ATOMIC_FLAG_INIT;
  uint64_t signature = 0;
  size_t count = 0, seconds = 0;
  Track tracks[facetrack::kMax];
  float lo[facetrack::kMax], hi[facetrack::kMax], last[facetrack::kMax];
  uint32_t moves[facetrack::kMax], unset[facetrack::kMax];
  uint32_t frames[2]{}, wrote[2]{}, layouts = 0, odd = 0;
  int from = 0; // the step its tracks were read in
};
Face g_faces[3];
enum Write : int { WriteNone, WriteAll, WriteOne };
std::atomic<int> g_write{WriteNone}, g_one{-1};
std::atomic<bool> g_inCloth{false}, g_inPose{false}, g_faceFault{false};

// SEH only: no destructors in here. step: 0 cloth, 1 pose.
void atFace(uint64_t state, float *frame, const uint8_t *layout, int step) {
  for (Face &f : g_faces) {
    if (!state || f.state.load(std::memory_order_acquire) != state) continue;
    if (f.busy.test_and_set(std::memory_order_acquire)) return;
    __try {
      const uint64_t sig = facetrack::signature(layout);
      if (f.layouts && step != f.from && sig != f.signature) { // laid out another way there: leave it
        ++f.odd;
        f.busy.clear(std::memory_order_release);
        return;
      }
      if (sig != f.signature || !f.layouts) {
        f.from = step;
        f.count = facetrack::find(layout, f.tracks);
        f.signature = sig;
        ++f.layouts;
        f.seconds = 0;
        for (size_t i = 0; i < f.count; ++i) {
          f.lo[i] = 1e9f, f.hi[i] = -1e9f, f.last[i] = 0.f, f.moves[i] = f.unset[i] = 0;
          f.seconds += f.tracks[i].second;
        }
      }
      ++f.frames[step];
      const int write = &f == &g_faces[0] ? g_write.load() : WriteNone, one = g_one.load();
      const bool here = (step == 0 ? g_inCloth : g_inPose).load();
      for (size_t i = 0; i < f.count; ++i) {
        float *v = frame + f.tracks[i].at;
        if (step == f.from && write == WriteNone) { // as the game has it
          if (facetrack::get<uint32_t>(reinterpret_cast<const uint8_t *>(v), 0) == facetrack::kUnset) ++f.unset[i];
          else {
            if (*v < f.lo[i]) f.lo[i] = *v;
            if (*v > f.hi[i]) f.hi[i] = *v;
            if (*v != f.last[i]) ++f.moves[i];
            f.last[i] = *v;
          }
        }
        if (here && (write == WriteAll || (write == WriteOne && int(i) == one))) {
          for (int k = 0; k < f.tracks[i].floats; ++k) v[k] = 1.f;
          ++f.wrote[step];
        }
      }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
      g_faceFault.store(true);
    }
    f.busy.clear(std::memory_order_release);
    return;
  }
}

template <class T> T at(const uint8_t *p, size_t off) { return *reinterpret_cast<const T *>(p + off); }

void onCloth(uint8_t *job) { // from posehook's cloth detour
  if (g_faceFault.load(std::memory_order_relaxed)) return;
  __try {
    float *frame = at<float *>(job, 0x28);
    const uint8_t *layout = at<const uint8_t *>(job, 0x30), *component = at<const uint8_t *>(job, 0x38);
    const uint8_t *a = component ? at<const uint8_t *>(component, 0x98) : nullptr;
    const uint8_t *b = a ? at<const uint8_t *>(a, 0x80) : nullptr;
    if (frame && layout && b) atFace(at<uint64_t>(b, 0x40), frame, layout, 0);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_faceFault.store(true);
  }
}

// The job around the pose pass: +0x28 frame, +0x30 pose state, +0x40 component + 0xB0.
constexpr uint64_t kPoseJobRva = 0x048AB3F0u;
constexpr uint8_t kPoseJobBytes[16] = {0x41, 0x57, 0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x30, 0x48, 0x8B, 0x41, 0x40, 0x48};
using PoseJobFn = uint64_t (*)(uint8_t *job);
PoseJobFn g_poseJob = nullptr;
vise_handle_t g_poseJobHook{};

void readPoseJob(uint8_t *job) {
  __try {
    float *frame = at<float *>(job, 0x28);
    const uint64_t state = at<uint64_t>(job, 0x30);
    bool ours = false;
    for (Face &f : g_faces) ours = ours || (state && f.state.load(std::memory_order_relaxed) == state);
    const uint8_t *inside = at<const uint8_t *>(job, 0x40);
    if (!ours || !frame || !inside) return;
    const uint8_t *component = inside - 0xB0; // sure it is one: it leads to the same pose state
    const uint8_t *a = at<const uint8_t *>(component, 0x98), *b = a ? at<const uint8_t *>(a, 0x80) : nullptr;
    if (b && at<uint64_t>(b, 0x40) == state) atFace(state, frame, component + 8, 1);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_faceFault.store(true);
  }
}
uint64_t poseJobDetour(uint8_t *job) {
  if (job && !g_faceFault.load(std::memory_order_relaxed)) readPoseJob(job);
  return g_poseJob(job);
}

int g_faceStep = 0, g_said = -1;
double g_faceAt = 0;

void endFace(const char *why) {
  g_write = WriteNone;
  g_inCloth = g_inPose = false;
  for (Face &f : g_faces) f.state = 0;
  pose::tapCloth(nullptr);
  g_faceStep = 0;
  game::log("test: face: %s%s", why, g_faceFault ? "; it hit bad memory and is off until the game restarts" : "");
}

void logFace(int i, const char *who) {
  Face &f = g_faces[i];
  if (!f.state) return;
  while (f.busy.test_and_set(std::memory_order_acquire)) YieldProcessor();
  int moving = 0, empty = 0;
  for (size_t k = 0; k < f.count; ++k) moving += f.moves[k] > 1, empty += f.hi[k] < f.lo[k];
  game::log("test: face: %s: %zu controls (%zu of the second kind), %d moving, %d never set; %u cloth steps, %u pose steps, %u layouts, %u laid out another way", who,
            f.count, f.seconds, moving, empty, f.frames[0], f.frames[1], f.layouts, f.odd);
  for (size_t k = 0; k < f.count; ++k)
    if (f.hi[k] >= f.lo[k])
      game::log("test: face: %s #%zu %08X%s, %d floats at %d: %.3f to %.3f, changed %u times, unset %u", who, k, f.tracks[k].id,
                f.tracks[k].second ? " (2nd)" : "", f.tracks[k].floats, f.tracks[k].at, f.lo[k], f.hi[k], f.moves[k], f.unset[k]);
  f.busy.clear(std::memory_order_release);
}

void face() {
  const double now = game::now();
  if (g_faceStep == 0) {
    if (!chord('N') || g_faceFault) return;
    if (!pose::active()) return game::log("test: face: the pose hook is off");
    const Entity me = game::playerPed();
    std::vector<Entity> who{me};
    for (const Entity &p : nat::nearbyPeds(me))
      if (who.size() < 3 && nat::exists(p) && !nat::isAnimal(p)) who.push_back(p);
    for (size_t i = 0; i < 3; ++i) {
      Face &f = g_faces[i];
      f.state = 0;
      while (f.busy.test_and_set(std::memory_order_acquire)) YieldProcessor();
      f.signature = 0;
      f.count = f.seconds = 0;
      f.odd = f.layouts = f.frames[0] = f.frames[1] = f.wrote[0] = f.wrote[1] = 0;
      f.busy.clear(std::memory_order_release);
      if (i < who.size()) f.state = pose::stateOf(who[i]);
    }
    pose::tapCloth(&onCloth);
    game::log("test: face: started; %zu people", who.size());
    g_faceStep = 1;
    g_faceAt = now;
  }
  Face &me = g_faces[0];
  if (g_faceFault) return endFace("stopped");
  if (pose::stateOf(game::playerPed()) != me.state) return endFace("stopped: the player's body changed");
  const double t = now - g_faceAt;
  auto next = [&] { ++g_faceStep; g_faceAt = now; };
  auto wrote = [&](const char *what) {
    game::log("test: face: %s: %u values in the cloth step, %u in the pose step", what, me.wrote[0], me.wrote[1]);
  };
  switch (g_faceStep) {
  case 1:
    label("Face test 1 of 4: turn the view to your character's face");
    if (t < 8.0) return;
    logFace(0, "player");
    logFace(1, "person 1");
    logFace(2, "person 2");
    if (!me.count) return endFace("no controls in the player's frame");
    g_inCloth = true;
    g_write = WriteAll;
    next();
    return;
  case 2:
    label("Face test 2 of 4: does the face change now? (cloth step)");
    if (t < 4.0) return;
    wrote("all, cloth step");
    g_inCloth = false;
    g_inPose = true;
    next();
    return;
  case 3:
    label("Face test 3 of 4: does the face change now? (pose step)");
    if (t < 4.0) return;
    wrote("all, pose step");
    g_write = WriteNone;
    g_one = -1;
    g_inCloth = true;
    g_said = -1;
    next();
    return;
  case 4: { // half a second each; the first second nothing, to see the face at rest
    const int k = t < 1.0 ? -1 : int((t - 1.0) / 0.5);
    if (k >= int(me.count)) {
      wrote("one by one");
      return endFace("done");
    }
    g_one = k;
    g_write = WriteOne;
    if (k < 0) return label("Face test 4 of 4: one control at a time");
    if (k != g_said) game::log("test: face: now #%d %08X", k, me.tracks[k].id);
    g_said = k;
    label("Face test 4 of 4: control " + std::to_string(k) + " of " + std::to_string(me.count - 1));
    return;
  }
  }
}

bool same(uintptr_t where, const uint8_t *bytes, size_t n) {
  __try {
    return memcmp(reinterpret_cast<const void *>(where), bytes, n) == 0;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

} // namespace

void init() {
  g_blastOn = paths::iniInt("TestBlast", 0) == 1;
  g_faceOn = paths::iniInt("TestFace", 0) == 1;
  if (g_blastOn) game::log("test: blast is on: Ctrl+Shift+B in the game");
  if (!g_faceOn) return;
  game::log("test: face is on: Ctrl+Shift+N in the game");
  const vise_host_api_v1 *host = viseHost();
  const uintptr_t base = reinterpret_cast<uintptr_t>(getGameBase());
  if (!host || host->abi_minor < 6 || !host->register_hook || !base || !same(base + kPoseJobRva, kPoseJobBytes, 16))
    return game::log("test: face: the pose step isn't where it should be; only the cloth step is tried");
  vise_hook_desc_v1 d{};
  d.size = sizeof(d);
  d.target_rva = kPoseJobRva;
  d.detour = reinterpret_cast<void *>(&poseJobDetour);
  d.original = reinterpret_cast<void **>(&g_poseJob);
  d.expected = kPoseJobBytes;
  d.expected_len = sizeof(kPoseJobBytes);
  const vise_status_t st = host->register_hook(host->ctx, &d, &g_poseJobHook);
  game::log("test: face: pose step %s", st == VISE_OK ? "hooked" : vise_status_name(st));
}

void tick() {
  if (!g_blastOn && !g_faceOn) return;
  if (recorder::recording()) { // the labels and the held world don't belong in a clip
    if (g_blastStep) endBlast("stopped: recording");
    if (g_faceStep) endFace("stopped: recording");
    return;
  }
  if (g_blastOn && !g_faceStep) blast();
  if (g_faceOn && !g_blastStep) face();
}

void stop() {
  if (g_blastStep) endBlast("stopped: the editor opened");
  if (g_faceStep) endFace("stopped: the editor opened");
}

} // namespace ve::trials
