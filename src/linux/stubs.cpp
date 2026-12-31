// ViceEditor on Linux - what has no part to play here, or is done another way.
//   ReShade, IGCS, the phone camera and Simple Camera's renderer are Windows programs'
//   other halves; Vice Editor starts none of them.
//   The game's HUD is hidden on Windows by skipping its D3D12 draws; there is no
//   D3D12 here to hook, so only the game's own switches are used (nat.h).
//   Notifications are drawn by the UI kit (lnx::drawToasts).
#include "game.h"
#include "igcs_bridge.h"
#include "main.h"
#include "overlay.h"
#include "platform.h"
#include "phonecam.h"
#include "render.h"
#include "reshade_link.h"
#include "ve/hudhide.h"
#include "ve/vui.h"

#include <mutex>

namespace rs {
void tryLink() {}
bool linked() { return false; }
void shutdown() {}
void publish(std::vector<Prim> &&) {}
void clear() {}
float textWidthPerSize(const char *s) { return float(strlen(s)) * 0.5f; }
void setHideUi(bool) {}
bool hidingUi() { return false; }
void logPlaneStats() {}
} // namespace rs

namespace render { // the settings file still names these
float g_Fps = 30.0f;
int g_FlushFrames = 1;
int g_BlurSamples = 1;
int g_Format = 0;
int g_JpegQuality = 90;
float g_HighlightBoost = 0.3f;
float g_RangeStart = 0.0f;
float g_RangeEnd = 0.0f;
void init() {}
bool addonPresent() { return false; }
void request() {}
bool pending() { return false; }
void runIfRequested() {}
bool active() { return false; }
float timeScale() { return 1.f; }
} // namespace render

namespace phone { // the settings file still names these
bool g_Enabled = true;
int g_Port = 8790;
bool g_Network = false;
float g_Scale = 1.0f;
float g_Smoothing = 0.0f;
bool g_LockRoll = false;
int g_RollTurn = 0;
bool g_UsePhoneFov = true;
float g_RecordRate = 30.0f;
float g_Latency = 50.0f;
int g_MoveMode = 0;
float g_MaxSpeed = 6.0f;
void tick() {}
bool driveCamera(float, float &, float &, float &, float &, float &, float &, float &) { return false; }
bool movesPosition() { return false; }
void recalibrate() {}
void toggleRecord() {}
bool recording() { return false; }
float recordSeconds() { return 0.f; }
bool driving() { return false; }
const char *status() { return "not on Linux"; }
void shutdown() {}
} // namespace phone

void IGCS_TryConnect() {}
void IGCS_UpdateData(float, float, float, float, float, float, float, bool) {}
bool IGCS_IsConnected() { return false; }
bool IGCS_IsSessionActive() { return false; }

namespace ve::hudhide {
bool install() { return false; }
void setHidden(bool) {}
bool hidden() { return false; }
void notePresent(void *) {}
std::string status() { return "hud: on Linux only the game's own switches hide it"; }
} // namespace ve::hudhide

void overlayStart() {}
void overlayBeginFrame() {}
void overlayToasts() {}
void overlayEndFrame() {}
VH_API void drawRect(float, float, float, float, uint32_t) {}
VH_API void drawText(const char *, float, float, float, uint32_t, int) {}

namespace {
struct Toast { std::string text; ULONGLONG until; };
std::mutex g_lock;
std::vector<Toast> g_toasts;
} // namespace
VH_API void showNotification(const char *utf8) {
  game::log("notice: %s", utf8);
  std::lock_guard<std::mutex> l(g_lock);
  if (g_toasts.size() >= 4) g_toasts.erase(g_toasts.begin());
  g_toasts.push_back({utf8, GetTickCount64() + 5000});
}

namespace lnx {
void drawToasts() {
  using namespace ve::vui;
  std::lock_guard<std::mutex> l(g_lock);
  float y = 36.f;
  for (size_t i = 0; i < g_toasts.size();) {
    if (GetTickCount64() > g_toasts[i].until) {
      g_toasts.erase(g_toasts.begin() + long(i));
      continue;
    }
    const std::string s = fit(g_toasts[i].text, Font::Regular, 22.f, W() - 120.f);
    plate(36.f, y, measure(s, Font::Regular, 22.f) + 32.f, 44.f);
    text(s, 52.f, y + 9.f, Font::Regular, 22.f, col::Text);
    y += 52.f;
    ++i;
  }
}
} // namespace lnx
