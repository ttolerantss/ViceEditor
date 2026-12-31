// ViceEditor - hooks into the game's own UI (see gameui.h).
#include "gameui.h"
#include "lang.h"
#include "binds.h"
#include "game.h"
#include "input.h"
#include "paths.h"
#include "probe.h"
#include "recorder.h"
#include "vui.h"
#include "vise.h"
#include "vise/game_ui.hpp"

#include <windows.h>
#ifndef _WIN32
#include "linux/pengvin.h"
#endif

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cmath>
#include <cstdio>

const vise_host_api_v1 *viseHost();
void hostLog(const char *fmt, ...);

namespace ve::gameui {
namespace {

vise_gameui_api_v1 g_ui{};
bool g_uiReady = false;
uint32_t g_promptId = 0; // the game's own prompt, while it is up
std::string g_promptText;
bool g_promptFailed = false;
int g_promptLost = 0;

vise_handle_t g_pauseEntry{};
std::atomic<bool> g_openRequested{false};

bool has(size_t offsetEnd) { return g_uiReady && g_ui.size >= offsetEnd; }
#define UI_HAS(field) has(offsetof(vise_gameui_api_v1, field) + sizeof(g_ui.field))

// Script ticks since start: the script loop bumps it (editorRequested), and it
// stands still while the game is paused.
std::atomic<uint32_t> g_ticks{0};

void pressEsc() {
#ifdef _WIN32
  INPUT in{};
  in.type = INPUT_KEYBOARD;
  in.ki.wVk = VK_ESCAPE;
  in.ki.wScan = WORD(MapVirtualKeyA(VK_ESCAPE, MAPVK_VK_TO_VSC));
  SendInput(1, &in, sizeof(INPUT));
  Sleep(90); // held for a few game frames: a same-instant down/up is never seen
  in.ki.dwFlags = KEYEVENTF_KEYUP;
  SendInput(1, &in, sizeof(INPUT));
#else // only PengVIn's VISE has a pause menu row on Linux
  for (bool down : {true, false})
    if (const pengvin_host_api_t *h = lnx::pv::host()) {
      h->input_ext.inject_key(h->input_ext.ctx, VK_ESCAPE, down);
      Sleep(90);
    }
#endif
}

// Leave the pause menu the way Photo Studio does: as soon as the row is picked.
// First the game's own unpause request (what SET_GAME_PAUSED(FALSE) writes,
// Simple Camera's probe), then, if scripts still don't run, Esc as the player
// would press it. Gives up after a few tries.
DWORD WINAPI closePauseThread(void *) {
  Sleep(60);
  uint32_t before = g_ticks.load();
  bool unpaused = probe::requestUnpause();
  for (int attempt = 0; attempt < 3; ++attempt) {
    Sleep(attempt == 0 && unpaused ? 300 : 200);
    if (g_ticks.load() != before) return 0; // scripts run again: the menu is gone
    pressEsc();
  }
  return 0;
}

int32_t VISE_CALL onPauseSelect(void *, vise_handle_t) {
  g_openRequested = true;
  if (paths::iniInt("PauseAutoClose", 1)) {
    if (HANDLE t = CreateThread(nullptr, 0, closePauseThread, nullptr, 0, nullptr)) CloseHandle(t);
  }
  return 1; // handled: no VISE page, no cloned Settings action
}

void registerPauseEntry() {
  const vise_host_api_v1 *host = viseHost();
  if (!host || host->abi_minor < 5 || !host->register_pause_entry) {
    hostLog("gameui: no pause-menu entries on this VISE; open the editor with its key");
    return;
  }
  int32_t cap = 0;
  vise_str_view_t name{"pause_menu", 10};
  if (host->query_capability(host->ctx, name, &cap) != VISE_OK || !cap) {
    hostLog("gameui: pause_menu capability off; open the editor with its key");
    return;
  }
  vise_pause_entry_desc_v1 d{};
  d.size = host->abi_minor >= 9 ? sizeof(d) : VISE_PAUSE_ENTRY_DESC_V15_SIZE;
  d.label = vise_str_view_t{"Vice Editor", 11};
  d.on_select = onPauseSelect;
  d.icon_kind = VISE_PAUSE_ICON_STOCK;
  d.icon_index = uint32_t(paths::iniInt("PauseIconIndex", 4)); // a stock child's icon; 0..5
  // VISE 0.9.8 lists plugins on a page of its own, "VISE Plugins", unless they ask
  // for a row on the pause menu itself (VISE_PAUSE_ENTRY_FLAG_TOP_LEVEL). Older
  // ones refuse the flag and give every plugin a row anyway; so without it next,
  // which is also the way in when the pause menu has no room for another row.
  constexpr uint32_t kTopLevel = 1u;
  vise_status_t st = VISE_ERR_NOT_SUPPORTED;
  for (uint32_t flags : {kTopLevel, 0u}) {
    d.flags = flags;
    d.icon_kind = VISE_PAUSE_ICON_STOCK;
    st = host->register_pause_entry(host->ctx, &d, &g_pauseEntry);
    if (st == VISE_ERR_NOT_SUPPORTED && d.size == sizeof(d)) { // icon not supported: plain row
      d.icon_kind = VISE_PAUSE_ICON_DEFAULT;
      st = host->register_pause_entry(host->ctx, &d, &g_pauseEntry);
    }
    if (st == VISE_OK) break;
    hostLog("gameui: pause entry%s: %s", flags ? " on the menu itself" : "", vise_status_name(st));
  }
  if (st == VISE_OK) hostLog("gameui: pause entry added%s", d.flags ? " on the menu itself" : "");
}

} // namespace

void init() {
#ifdef _WIN32
  using GetFn = int(VISE_CALL *)(void *, uint32_t);
  HMODULE core = GetModuleHandleW(L"vise_core.dll");
  GetFn get = core ? reinterpret_cast<GetFn>(GetProcAddress(core, "vise_core_get_gameui_api")) : nullptr;
  if (get && get(&g_ui, sizeof(g_ui)) && g_ui.available && g_ui.version >= 1) g_uiReady = true;
#endif
  hostLog("gameui: native UI table %s", g_uiReady ? "found" : "not found (drawn prompt instead)");
  registerPauseEntry();
}

void shutdown() {
  const vise_host_api_v1 *host = viseHost();
  if (host && g_pauseEntry.id && host->unregister_pause_entry) host->unregister_pause_entry(host->ctx, g_pauseEntry);
  g_pauseEntry = {};
}

// What the prompt would say now, and the action whose picture it shows. Empty: the drawn one.
static std::string promptWanted(uint32_t &action) {
  static const int mode = paths::iniInt("NativePrompt", 1);
  action = 0;
  if (mode == 0) return "";
  if (input::padInUse() && binds::hasPad(binds::Act::Record)) {
    std::string before;
    action = binds::padPrompt(binds::Act::Record, before);
    if (!action) return ""; // View and Menu have no picture
    return before.empty() ? lang::tr("Hold to Stop Recording", "game") : lang::trf("Stop Recording: Hold {key} +", {{"key", before}}, "game");
  }
  // The game only has pictures of controller buttons; VODKA draws the key it has
  // bound to one over it, which would be the wrong key. Mode 2 tries a prompt
  // without a button: the game takes an action it doesn't know as none.
  if (mode != 2) return "";
  action = 0x56454E4Fu;
  return lang::trf("Stop Recording [{key}]", {{"key", recorder::keyName(false)}}, "game");
}

void promptUpdate(bool recording) {
  static double s_checked = 0;
  uint32_t action = 0;
  std::string text = recording && g_uiReady && !g_promptFailed ? promptWanted(action) : "";
  const double now = game::now();
  // It belongs to the game script it was made in, and goes when that ends.
  if (g_promptId && text == g_promptText && now - s_checked > 1.0 && UI_HAS(prompt_shown)) {
    s_checked = now;
    int32_t there = 0;
    if (g_ui.prompt_shown(g_ui.ctx, g_promptId, &there) == VISE_OK && !there) {
      promptHide();
      if (++g_promptLost > 3) g_promptFailed = true; // it won't stay: draw ours
      if (g_promptFailed) return;
    }
  }
  if (g_promptId && text != g_promptText) promptHide();
  if (!recording) { // the next recording tries again
    g_promptFailed = false;
    g_promptLost = 0;
  }
  if (text.empty() || g_promptId) return;
  // Only a picture: the prompt's own button is never asked for. When it was (the
  // button was A, the handbrake), braking ended the take.
  vise_status_t st = VISE_ERR_NOT_SUPPORTED;
  if (UI_HAS(prompt_show_for)) st = g_ui.prompt_show_for(g_ui.ctx, text.c_str(), action, &g_promptId);
  if (st != VISE_OK) g_promptId = 0;
  g_promptFailed = !g_promptId;
  g_promptText = text;
  s_checked = now;
  hostLog("gameui: prompt \"%s\" %s", text.c_str(), g_promptId ? "shown" : vise_status_name(st));
}

void promptHide() {
  if (g_promptId && UI_HAS(prompt_hide)) g_ui.prompt_hide(g_ui.ctx, g_promptId);
  g_promptId = 0;
}

// The HUD's text on the picture: no plate, a dark outline all round
// (BUTTON_PROMPT_TEXT: 12 px of #111111 at 2160p).
static void outlined(const std::string &s, float x, float y, vui::Font f, float px, uint32_t c) {
  for (int i = 0; i < 12; ++i) {
    const float a = float(i) * 0.5235988f;
    vui::text(s, x + cosf(a) * 2.5f, y + sinf(a) * 2.5f, f, px, vui::col::InkX, vui::Right);
  }
  vui::text(s, x, y, f, px, c, vui::Right);
}

void recordingBadge(float seconds) {
  using namespace vui;
  // HUD safeframe 95% x 90% (layout.md); prompts sit bottom right.
  const float right = W() - W() * 0.025f, bottom = H() - H() * 0.05f;
  int s = int(seconds);
  char t[32];
  snprintf(t, sizeof(t), "%02d:%02d", s / 60, s % 60);
  bool blink = fmodf(time(), 1.0f) < 0.6f;

  float y = g_promptId ? bottom - 92.f : bottom - 66.f; // above the prompt
  float tw = measure(t, Font::Mono, 22.f);
  outlined(t, right, y, Font::Mono, 22.f, col::Text);
  rect(right - tw - 26.f, y + 5.f, 16.f, 16.f, col::InkX, 8.f);
  rect(right - tw - 24.f, y + 7.f, 12.f, 12.f, blink ? col::Rec : withAlpha(col::Rec, 0.35f), 6.f);
  if (g_promptId) return;
  // The prompt, for the keyboard: the game only has pictures of a pad's buttons.
  const bool pad = input::padInUse();
  const std::string key = recorder::keyName(pad);
  constexpr float kKey = 20.f, kLabel = 26.f;
  const float kw = std::max(measure(key, Font::Condensed, kKey) + 12.f, kKey * 1.4f), ky = bottom - 30.f;
  rect(right - kw - 2.5f, ky - 2.5f, kw + 5.f, kKey * 1.4f + 5.f, col::InkX, 7.f);
  glyph(right - kw, ky, key, kKey);
  outlined(lang::tr(pad ? "Hold to Stop Recording" : "Stop Recording", "game"), right - kw - 10.f, ky - 2.f, Font::Bold, kLabel, col::Text);
}

void notice(const char *title, const char *body) {
  uint32_t id = 0;
  vise_status_t st = VISE_ERR_NOT_SUPPORTED;
  if (UI_HAS(notice_show)) st = g_ui.notice_show(g_ui.ctx, VISE_GAMEUI_NOTICE_TOAST, title, body, 0, 0.f, nullptr, 0, &id);
  if (st == VISE_OK) return;
  hostLog("gameui: the game's own message: %s", vise_status_name(st));
  showNotification((std::string(title) + ": " + body).c_str());
}

bool editorRequested() {
  g_ticks.fetch_add(1);
  return g_openRequested.exchange(false);
}

} // namespace ve::gameui
