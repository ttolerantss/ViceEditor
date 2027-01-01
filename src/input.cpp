// Simple Camera (ViceHook) - input (see input.h).
#include "input.h"
#include "reshade_link.h"
#include "game.h"
#include "probe.h"
#include "runner.h"
#include <psapi.h>
#include <intrin.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <string>

namespace input {

namespace {
// ---- keyboard (fed by ViceHook's handler, script thread) ----
bool g_down[256] = {};
int g_presses[256] = {};
bool g_pressedNow[256] = {};

// ---- pad ----
typedef BOOL (*GetPadStateFn)(VhPad *);
typedef DWORD(WINAPI *XInputGetStateFn)(DWORD, void *);
GetPadStateFn g_getPad = nullptr;
XInputGetStateFn g_xinput = nullptr;
Pad g_pad;
WORD g_padPrev = 0;
bool g_padUsed = false;

// All controllers as one: an idle one in the first slot doesn't hide the one in
// use. Empty slots are slow to ask, so they are looked at now and then.
bool readXInput(VhPad &out) {
  static bool s_there[4] = {true, true, true, true};
  static ULONGLONG s_next = 0;
  if (!g_xinput) return false;
  const bool look = GetTickCount64() >= s_next;
  if (look) s_next = GetTickCount64() + 3000;
  auto far_ = [](SHORT a, SHORT b) { return abs(int(a)) >= abs(int(b)) ? a : b; };
  bool any = false;
  for (DWORD i = 0; i < 4; ++i) {
    if (!s_there[i] && !look) continue;
    struct { DWORD packet; VhPad pad; } st{};
    const bool ok = g_xinput(i, &st) == ERROR_SUCCESS;
    static bool s_told[4] = {}; // once per connection: it was logged every 3 s
    if (ok != s_told[i]) game::log("input: controller %s slot %lu", ok ? "in" : "gone from", i);
    s_told[i] = ok;
    s_there[i] = ok;
    if (!ok) continue;
    any = true;
    out.buttons |= st.pad.buttons;
    out.leftTrigger = std::max(out.leftTrigger, st.pad.leftTrigger);
    out.rightTrigger = std::max(out.rightTrigger, st.pad.rightTrigger);
    out.thumbLX = far_(out.thumbLX, st.pad.thumbLX);
    out.thumbLY = far_(out.thumbLY, st.pad.thumbLY);
    out.thumbRX = far_(out.thumbRX, st.pad.thumbRX);
    out.thumbRY = far_(out.thumbRY, st.pad.thumbRY);
  }
  return any;
}

// ---- mouse (low-level hook on its own thread) ----
std::atomic<long> g_mx{0}, g_my{0}, g_wheel{0};
std::atomic<bool> g_capture{false};
std::atomic<bool> g_alive{false}; // hook has seen real motion
std::atomic<long> g_setX{LONG_MIN}, g_setY{LONG_MIN};
std::atomic<unsigned long long> g_heartbeat{0}; // script loop's last tick
std::atomic<bool> g_threadRunning{false};
HHOOK g_hook = nullptr;
HHOOK g_kbHook = nullptr;
std::atomic<bool> g_fullPause{false}, g_fullPauseReleased{false};
std::atomic<int> g_pauseKey1{0}, g_pauseKey2{0};
float g_dx = 0, g_dy = 0;
int g_dw = 0;

// ---- keeping keys and the mouse from the game (see blockGame) ----
// larp reads the keyboard and mouse through raw input, which ViceHook's
// blockGameInput (a GetAsyncKeyState hook) never touches: the player walked,
// jumped and shot under the free camera. The low-level hooks swallow the
// events before raw input is made, and keep the key state for us instead.
std::atomic<unsigned> g_blockFlags{0};
std::atomic<unsigned long long> g_blockAt{0};
unsigned g_blockNext = 0;              // asked during this frame (script thread)
unsigned g_blockStanding = 0;          // asked for until further notice
std::atomic<bool> g_kbHookOn{false};   // keys come from the hook, not the handler
std::atomic<bool> g_llDown[256];
std::atomic<int> g_llPress[256];
std::atomic<bool> g_keySwallowed[256]; // its down was swallowed: swallow its up too
std::atomic<bool> g_keyPassedHeld[256];// its down reached the game: let it finish
std::atomic<unsigned> g_btnSwallowed{0};
std::atomic<unsigned> g_btnDown{0}, g_btnPress{0};
unsigned g_btnPressedNow = 0;

// ---- the menus' pointer (client pixels of the game window) ----
std::atomic<bool> g_curOn{false}, g_curMoved{false};
std::atomic<unsigned long long> g_curAt{0};
std::atomic<long> g_curX{0}, g_curY{0}, g_curW{0}, g_curH{0};
bool g_curMovedNow = false;

// ---- larp's pad reads (its XInputGetState import entry) ----
struct PadRead { DWORD packet; VhPad pad; };
typedef DWORD(WINAPI *XInputGetStateRaw)(DWORD, PadRead *);
XInputGetStateRaw g_larpXInput = nullptr; // what larp's entry pointed to
std::atomic<bool> g_padHookCalled{false}, g_padHookBlocked{false};

// ---- ReShade overlay (an add-on event) ----
std::atomic<bool> g_overlayOpen{false};

bool foreground() {
  HWND fg = GetForegroundWindow();
  DWORD pid = 0;
  if (fg) GetWindowThreadProcessId(fg, &pid);
  return fg && pid == GetCurrentProcessId();
}

// A block lapses when the script loop stops asking (pause menu, loading, a
// stalled script): the player is never left without keys.
bool blocking(unsigned what) {
  return (g_blockFlags.load() & what) && GetTickCount64() - g_blockAt.load() < 500 && !g_overlayOpen.load() &&
         foreground();
}

// Keys the game keeps even while blocked: other tools' menus and hotkeys
// (F-keys: ours, Kerosene, larp; Insert and ` for ViceHook; Home/PgUp/End for
// ReShade; the numpad for ViceMenu/Kerosene), the system's, and Alt chords.
bool passKey(int vk, DWORD flags) {
  if (vk >= VK_F1 && vk <= VK_F24) return true;
  if (vk >= VK_NUMPAD0 && vk <= VK_DIVIDE) return true;
  if (vk >= VK_BROWSER_BACK && vk <= VK_LAUNCH_APP2) return true;
  switch (vk) {
  case VK_ESCAPE: case VK_INSERT: case VK_DELETE: case VK_HOME: case VK_END: case VK_PRIOR: case VK_NEXT:
  case VK_SNAPSHOT: case VK_PAUSE: case VK_LWIN: case VK_RWIN: case VK_APPS: case VK_MENU: case VK_LMENU:
  case VK_RMENU: case VK_NUMLOCK: case VK_CAPITAL: case VK_SCROLL: case VK_OEM_3:
    return true;
  }
  return (flags & LLKHF_ALTDOWN) != 0; // Alt+Tab, Alt+Enter, Alt+F4
}

DWORD WINAPI PadHook(DWORD slot, PadRead *st) {
  DWORD r = g_larpXInput(slot, st);
  if (!g_padHookCalled.exchange(true)) game::log("input: the runner reads the pad through the patched XInputGetState");
  if (r == ERROR_SUCCESS && st && blocking(kBlockPad)) {
    WORD keep = blocking(kBlockMenu) ? 0 : st->pad.buttons & (0x0010 | 0x0020); // Start, Back
    bool any = st->pad.buttons != keep || st->pad.leftTrigger || st->pad.rightTrigger;
    memset(&st->pad, 0, sizeof(st->pad));
    st->pad.buttons = keep;
    if (any && !g_padHookBlocked.exchange(true)) game::log("input: pad kept from the game (first time)");
  }
  return r;
}

// Point larp.exe's import of xinput1_4!XInputGetState at PadHook. The module
// is then pinned: an import entry can't be handed back safely across ViceHook
// reloads (a newer copy would chain to an unloaded one), so each copy stays
// loaded and an old copy's hook just passes through once its loop stops.
void hookLarpPad() {
  HMODULE exe = runnerModule();
  auto base = reinterpret_cast<BYTE *>(exe);
  auto dos = reinterpret_cast<IMAGE_DOS_HEADER *>(base);
  if (dos->e_magic != IMAGE_DOS_SIGNATURE) return;
  auto nt = reinterpret_cast<IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
  const IMAGE_DATA_DIRECTORY &dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
  if (!dir.VirtualAddress) return;
  for (auto imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR *>(base + dir.VirtualAddress); imp->Name; ++imp) {
    if (_stricmp(reinterpret_cast<const char *>(base + imp->Name), "xinput1_4.dll") != 0) continue;
    if (!imp->OriginalFirstThunk) break;
    auto names = reinterpret_cast<IMAGE_THUNK_DATA *>(base + imp->OriginalFirstThunk);
    auto slots = reinterpret_cast<IMAGE_THUNK_DATA *>(base + imp->FirstThunk);
    for (; names->u1.AddressOfData; ++names, ++slots) {
      if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
      auto byName = reinterpret_cast<IMAGE_IMPORT_BY_NAME *>(base + names->u1.AddressOfData);
      if (strcmp(reinterpret_cast<const char *>(byName->Name), "XInputGetState") != 0) continue;
      HMODULE pin = nullptr;
      if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                              reinterpret_cast<LPCSTR>(&PadHook), &pin))
        return;
      DWORD old = 0;
      if (!VirtualProtect(&slots->u1.Function, sizeof(slots->u1.Function), PAGE_READWRITE, &old)) return;
      g_larpXInput = reinterpret_cast<XInputGetStateRaw>(slots->u1.Function);
      slots->u1.Function = reinterpret_cast<ULONG_PTR>(&PadHook);
      VirtualProtect(&slots->u1.Function, sizeof(slots->u1.Function), old, &old);
      game::log("input: the runner's XInputGetState import patched (pad blocking)");
      return;
    }
  }
  game::log("input: the runner has no XInputGetState import; the pad can't be kept from the game");
}

// ---- larp's other way to the pad: SDL3 ----
// Newer runners load SDL3.dll and ask it for each button and axis, and only fall
// back on XInput: the block above was never reached, so X, the sticks and the
// d-pad still drove the car behind the editor. SDL's exports each jump through a
// pointer in its own table; ours goes there. Its first use fills the table, so
// SDL_GetVersion is called before looking.
typedef bool(__cdecl *SdlButton)(void *, int);
typedef SHORT(__cdecl *SdlAxis)(void *, int);
std::atomic<SdlButton> g_sdlButton{nullptr};
std::atomic<SdlAxis> g_sdlAxis{nullptr};
std::atomic<bool> g_sdlBlocked{false};

// Only the runner's own reads: ViceHook reads PlayStation pads for us the same way.
bool fromRunner(const void *caller) {
  static const uintptr_t s_base = reinterpret_cast<uintptr_t>(runnerModule());
  static const uintptr_t s_size = [] {
    const BYTE *b = reinterpret_cast<const BYTE *>(s_base);
    return uintptr_t(reinterpret_cast<const IMAGE_NT_HEADERS *>(b + reinterpret_cast<const IMAGE_DOS_HEADER *>(b)->e_lfanew)->OptionalHeader.SizeOfImage);
  }();
  return reinterpret_cast<uintptr_t>(caller) - s_base < s_size;
}

// Another mod can have put a jump of its own over SDL's exports (seen in Tequila).
// Then that mod's function calls us, and who called the export is one step up.
const BYTE *g_sdlExport[2] = {nullptr, nullptr};
bool detoured(int i) { return g_sdlExport[i] && *g_sdlExport[i] == 0xE9; }
bool forRunner(const void *caller, int i) {
  if (fromRunner(caller)) return true;
  if (!detoured(i)) return false;
  void *up[8];
  const USHORT n = CaptureStackBackTrace(0, 8, up, nullptr);
  for (USHORT k = 0; k + 1 < n; ++k)
    if (up[k] == caller) return fromRunner(up[k + 1]);
  return false;
}

bool __cdecl SdlButtonHook(void *pad, int button) {
  const void *caller = _ReturnAddress(); // SDL's export only jumps here, so it is whoever called that
  const bool down = g_sdlButton.load()(pad, button);
  if (!down || !blocking(kBlockPad) || !forRunner(caller, 0)) return down;
  if (!blocking(kBlockMenu) && (button == 4 || button == 6)) return down; // Back, Start
  if (!g_sdlBlocked.exchange(true)) game::log("input: pad kept from the game, through SDL (first time)");
  return false;
}
SHORT __cdecl SdlAxisHook(void *pad, int axis) {
  const void *caller = _ReturnAddress();
  const SHORT v = g_sdlAxis.load()(pad, axis);
  return v && blocking(kBlockPad) && forRunner(caller, 1) ? SHORT(0) : v;
}

// The first bytes of an export as they are in the DLL's own file.
bool bytesOnDisk(HMODULE dll, const BYTE *at, BYTE *out, DWORD n) {
  const BYTE *base = reinterpret_cast<const BYTE *>(dll);
  const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + reinterpret_cast<const IMAGE_DOS_HEADER *>(base)->e_lfanew);
  const IMAGE_SECTION_HEADER *s = IMAGE_FIRST_SECTION(nt);
  const DWORD rva = DWORD(at - base);
  for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++s) {
    if (rva < s->VirtualAddress || rva - s->VirtualAddress + n > s->SizeOfRawData) continue;
    wchar_t path[MAX_PATH * 2];
    const DWORD len = GetModuleFileNameW(dll, path, DWORD(sizeof(path) / sizeof(path[0])));
    if (!len || len >= sizeof(path) / sizeof(path[0])) return false;
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER to;
    to.QuadPart = LONGLONG(s->PointerToRawData) + (rva - s->VirtualAddress);
    DWORD got = 0;
    const bool ok = SetFilePointerEx(f, to, nullptr, FILE_BEGIN) && ReadFile(f, out, n, &got, nullptr) && got == n;
    CloseHandle(f);
    return ok;
  }
  return false;
}

// The pointer an export jumps through (jmp [rip+x], with or without a REX prefix), or null.
void **sdlSlot(HMODULE sdl, const char *name) {
  const BYTE *f = reinterpret_cast<const BYTE *>(GetProcAddress(sdl, name));
  if (!f) return nullptr;
  BYTE code[7];
  memcpy(code, f, sizeof(code));
  if (code[0] == 0xE9 && !bytesOnDisk(sdl, f, code, sizeof(code))) return nullptr; // another mod's jump
  const BYTE *c = code;
  if (*c == 0x48) ++c, ++f;
  if (c[0] != 0xFF || c[1] != 0x25) return nullptr;
  int32_t rel = 0;
  memcpy(&rel, c + 2, sizeof(rel));
  BYTE *at = const_cast<BYTE *>(f) + 6 + rel;
  MODULEINFO mi{};
  if (!GetModuleInformation(GetCurrentProcess(), sdl, &mi, sizeof(mi))) return nullptr;
  BYTE *base = static_cast<BYTE *>(mi.lpBaseOfDll);
  if (at < base || at + sizeof(void *) > base + mi.SizeOfImage || (reinterpret_cast<uintptr_t>(at) & 7)) return nullptr;
  return reinterpret_cast<void **>(at);
}

// Tried now and then until the runner has loaded SDL. As with XInput, this copy stays loaded.
void hookSdlPad() {
  static bool s_done = false;
  static ULONGLONG s_next = 0;
  if (s_done || GetTickCount64() < s_next) return;
  s_next = GetTickCount64() + 2000;
  HMODULE sdl = GetModuleHandleW(L"SDL3.dll");
  if (!sdl) return;
  s_done = true;
  if (auto version = reinterpret_cast<int(__cdecl *)()>(GetProcAddress(sdl, "SDL_GetVersion"))) version();
  void **button = sdlSlot(sdl, "SDL_GetGamepadButton"), **axis = sdlSlot(sdl, "SDL_GetGamepadAxis");
  HMODULE pin = nullptr;
  DWORD was = 0, was2 = 0;
  if (!button || !axis || !*button || !*axis ||
      !GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                          reinterpret_cast<LPCSTR>(&SdlButtonHook), &pin) ||
      !VirtualProtect(button, sizeof(void *), PAGE_READWRITE, &was) || !VirtualProtect(axis, sizeof(void *), PAGE_READWRITE, &was2)) {
    game::log("input: SDL's pad functions aren't as expected; a pad read through SDL can't be kept from the game");
    return;
  }
  g_sdlExport[0] = reinterpret_cast<const BYTE *>(GetProcAddress(sdl, "SDL_GetGamepadButton"));
  g_sdlExport[1] = reinterpret_cast<const BYTE *>(GetProcAddress(sdl, "SDL_GetGamepadAxis"));
  g_sdlButton = reinterpret_cast<SdlButton>(*button);
  g_sdlAxis = reinterpret_cast<SdlAxis>(*axis);
  InterlockedExchangePointer(button, reinterpret_cast<void *>(&SdlButtonHook));
  InterlockedExchangePointer(axis, reinterpret_cast<void *>(&SdlAxisHook));
  game::log("input: the runner's SDL pad reads are watched (pad blocking)%s", detoured(0) || detoured(1) ? "; another mod sits in front of them" : "");
}

// WingVIn opens PlayStation pads in SDL3 even when XInput has no controllers.
// Borrow only already-open pads, with SDL's lock held against disconnection.
bool readWingPad(VhPad &out) {
  HMODULE sdl = GetModuleHandleW(L"SDL3.dll");
  if (!sdl) return false;
  static auto list = reinterpret_cast<UINT *(*)(int *)>(GetProcAddress(sdl, "SDL_GetGamepads"));
  static auto padFor = reinterpret_cast<void *(*)(UINT)>(GetProcAddress(sdl, "SDL_GetGamepadFromID"));
  static auto release = reinterpret_cast<void (*)(void *)>(GetProcAddress(sdl, "SDL_free"));
  static auto lock = reinterpret_cast<void (*)()>(GetProcAddress(sdl, "SDL_LockJoysticks"));
  static auto unlock = reinterpret_cast<void (*)()>(GetProcAddress(sdl, "SDL_UnlockJoysticks"));
  static auto button = reinterpret_cast<SdlButton>(GetProcAddress(sdl, "SDL_GetGamepadButton"));
  static auto stick = reinterpret_cast<SdlAxis>(GetProcAddress(sdl, "SDL_GetGamepadAxis"));
  if (!list || !padFor || !release || !lock || !unlock || !button || !stick) return false;
  // SDL south/east/west/north, back/guide/start, sticks, shoulders, D-pad.
  constexpr WORD bits[] = {0x1000, 0x2000, 0x4000, 0x8000, 0x20, 0, 0x10, 0x40, 0x80, 0x100, 0x200, 1, 2, 4, 8};
  int count = 0;
  bool found = false;
  lock();
  UINT *ids = list(&count);
  for (int i = 0; ids && i < count; ++i) {
    void *pad = padFor(ids[i]);
    if (!pad) continue;
    found = true;
    for (int b = 0; b < int(sizeof(bits) / sizeof(bits[0])); ++b)
      if (button(pad, b)) out.buttons |= bits[b];
    auto merge = [](SHORT &dst, int value) {
      if (abs(value) > abs(int(dst))) dst = SHORT(std::min(value, 32767));
    };
    merge(out.thumbLX, stick(pad, 0));
    merge(out.thumbLY, -stick(pad, 1));
    merge(out.thumbRX, stick(pad, 2));
    merge(out.thumbRY, -stick(pad, 3));
    out.leftTrigger = std::max(out.leftTrigger, BYTE(std::max(0, int(stick(pad, 4))) >> 7));
    out.rightTrigger = std::max(out.rightTrigger, BYTE(std::max(0, int(stick(pad, 5))) >> 7));
  }
  release(ids);
  unlock();
  static bool last = false;
  if (found != last) game::log("input: WingVIn SDL gamepad %s", found ? "connected" : "disconnected");
  last = found;
  return found;
}

// ReShade's overlay state comes from reshade_link.cpp (registered there with the official add-on headers).
unsigned buttonBit(WPARAM wp, const MSLLHOOKSTRUCT *m, bool &down) {
  down = wp == WM_LBUTTONDOWN || wp == WM_RBUTTONDOWN || wp == WM_MBUTTONDOWN || wp == WM_XBUTTONDOWN;
  switch (wp) {
  case WM_LBUTTONDOWN: case WM_LBUTTONUP: return 1;
  case WM_RBUTTONDOWN: case WM_RBUTTONUP: return 2;
  case WM_MBUTTONDOWN: case WM_MBUTTONUP: return 4;
  case WM_XBUTTONDOWN: case WM_XBUTTONUP: return HIWORD(m->mouseData) == XBUTTON2 ? 16 : 8;
  }
  return 0;
}

// Real screen pixels, whatever the display scaling. The mouse hook is always told
// those, but the launchers aren't scaling aware: at 125% or 150% GetCursorPos
// would answer in smaller units, and every move look like a jump to the lower
// right (the camera spun, facing the ground).
struct RealPixels {
  DPI_AWARENESS_CONTEXT was = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  ~RealPixels() { if (was) SetThreadDpiAwarenessContext(was); }
};

bool cursorAt(POINT &p) {
  RealPixels real;
  return GetCursorPos(&p) != FALSE;
}

LRESULT CALLBACK MouseProc(int code, WPARAM wp, LPARAM lp) {
  if (code == HC_ACTION) {
    const MSLLHOOKSTRUCT *m = reinterpret_cast<const MSLLHOOKSTRUCT *>(lp);
    bool injected = (m->flags & LLMHF_INJECTED) != 0;
    bool swallow = !injected && blocking(kBlockMouse);
    bool down = false;
    if (wp == WM_MOUSEMOVE && cursorActive()) {
      POINT cur;
      if (cursorAt(cur) && !(m->pt.x == g_setX.load() && m->pt.y == g_setY.load())) {
        long x = g_curX.load() + m->pt.x - cur.x, y = g_curY.load() + m->pt.y - cur.y;
        long w = g_curW.load(), h = g_curH.load();
        g_curX = x < 0 ? 0 : (x >= w ? w - 1 : x);
        g_curY = y < 0 ? 0 : (y >= h ? h - 1 : y);
        g_curMoved = true;
      }
    }
    if (unsigned bit = buttonBit(wp, m, down)) {
      if (!down) g_btnDown &= ~bit;
      else if (foreground()) {
        g_btnDown |= bit;
        g_btnPress |= bit;
      }
      // A click whose press was kept from the game keeps its release too.
      if (down && swallow) { g_btnSwallowed |= bit; return 1; }
      if (!down && (g_btnSwallowed.fetch_and(~bit) & bit)) return 1;
    } else if ((wp == WM_MOUSEMOVE || wp == WM_MOUSEWHEEL || wp == WM_MOUSEHWHEEL) && swallow) {
      // Counted for the camera below, then kept from the game.
      if (g_capture.load() && wp == WM_MOUSEMOVE) {
        POINT cur;
        if (cursorAt(cur)) {
          long dx = m->pt.x - cur.x, dy = m->pt.y - cur.y;
          if (!(m->pt.x == g_setX.load() && m->pt.y == g_setY.load()) && (dx || dy)) {
            g_mx += dx;
            g_my += dy;
            g_alive = true;
          }
        }
      } else if (g_capture.load() && wp == WM_MOUSEWHEEL) {
        g_wheel += (short)HIWORD(m->mouseData);
      }
      return 1;
    }
  }
  if (code == HC_ACTION && g_capture.load() && !g_overlayOpen.load()) {
    const MSLLHOOKSTRUCT *m = reinterpret_cast<const MSLLHOOKSTRUCT *>(lp);
    if (wp == WM_MOUSEMOVE && !(m->flags & LLMHF_INJECTED)) {
      // The hook runs before the cursor moves: GetCursorPos is the old spot.
      POINT cur;
      if (cursorAt(cur)) {
        long dx = m->pt.x - cur.x, dy = m->pt.y - cur.y;
        // Our own SetCursorPos recentring must not count as motion.
        if (!(m->pt.x == g_setX.load() && m->pt.y == g_setY.load()) && (dx || dy)) {
          g_mx += dx;
          g_my += dy;
          g_alive = true;
        }
      }
    } else if (wp == WM_MOUSEWHEEL) {
      g_wheel += (short)HIWORD(m->mouseData);
    }
  }
  return CallNextHookEx(g_hook, code, wp, lp);
}

// The thread holds its own reference on this module (taken in ensureThread)
// and lets go with FreeLibraryAndExitThread once the script loop stops
// ticking for a few seconds. ViceHook's hot reload loads a fresh shadow copy of
// the plugin, so the old copy simply lingers until this thread is done with it
// - no DllMain wait, no code running in an unmapped module.
LRESULT CALLBACK KeyboardProc(int code, WPARAM wp, LPARAM lp) {
  if (code == HC_ACTION && g_fullPause.load() && (wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN)) {
    const KBDLLHOOKSTRUCT *k = reinterpret_cast<const KBDLLHOOKSTRUCT *>(lp);
    int vk = int(k->vkCode);
    if ((vk == g_pauseKey1.load() || vk == g_pauseKey2.load()) && foreground()) {
      g_fullPause = false;
      bool ok = probe::requestUnpause();
      g_fullPauseReleased = true;
      game::log("full pause: key 0x%02X pressed, unpause requested (%s)", vk, ok ? "written" : "FAILED");
    }
  }
  if (code == HC_ACTION) {
    const KBDLLHOOKSTRUCT *k = reinterpret_cast<const KBDLLHOOKSTRUCT *>(lp);
    int vk = int(k->vkCode);
    bool down = wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN;
    if (vk > 0 && vk < 256) {
      // Our own view of the keyboard (swallowed keys never reach
      // GetAsyncKeyState, so ViceHook's handler can't see them).
      if (down) {
        if (foreground()) {
          if (!g_llDown[vk].exchange(true)) ++g_llPress[vk];
        }
      } else {
        g_llDown[vk] = false;
      }
      if (down) {
        // Esc opens the pause menu: kept back while the editor is up, but not
        // our own Esc that closes that menu, or Alt+Esc and Ctrl+Esc. Its
        // repeats stay kept back when that very press closed the editor.
        const bool menuKey = vk == VK_ESCAPE && !(k->flags & (LLKHF_INJECTED | LLKHF_ALTDOWN)) &&
                             !g_llDown[VK_LCONTROL].load() && !g_llDown[VK_RCONTROL].load() &&
                             (blocking(kBlockMenu) || g_keySwallowed[vk].load());
        if (menuKey && !g_keyPassedHeld[vk].load()) {
          g_keySwallowed[vk] = true;
          return 1;
        }
        if (g_keyPassedHeld[vk].load()) {
          // held since before the block: its repeats and release stay the game's
        } else if (!(k->flags & LLKHF_INJECTED) && !passKey(vk, k->flags) && blocking(kBlockKeys)) {
          g_keySwallowed[vk] = true;
          return 1;
        } else {
          g_keyPassedHeld[vk] = true;
        }
      } else {
        g_keyPassedHeld[vk] = false;
        if (g_keySwallowed[vk].exchange(false)) return 1;
      }
    }
  }
  return CallNextHookEx(g_kbHook, code, wp, lp);
}

DWORD WINAPI HookThread(LPVOID param) {
  HMODULE self = static_cast<HMODULE>(param);
  // The hook is registered against user32, not this module. Windows stores the
  // procedure relative to hMod and finds that module again by NAME when it
  // calls the hook; during a ViceHook reload two shadow copies both named
  // SimpleCamera.asi are loaded, the lookup picked the wrong one, and the game
  // crashed jumping to garbage (12-09, inside PeekMessageW). user32 is loaded
  // once, at one address, so the procedure address always comes out right.
  g_hook = SetWindowsHookExW(WH_MOUSE_LL, MouseProc, GetModuleHandleW(L"user32.dll"), 0);
  g_kbHook = SetWindowsHookExW(WH_KEYBOARD_LL, KeyboardProc, GetModuleHandleW(L"user32.dll"), 0);
  if (!g_hook) game::log("input: SetWindowsHookEx failed (%lu)", GetLastError());
  for (int i = 0; i < 256; ++i) { g_llDown[i] = false; g_llPress[i] = 0; g_keySwallowed[i] = false; g_keyPassedHeld[i] = false; }
  g_btnSwallowed = 0;
  g_kbHookOn = g_kbHook != nullptr;
  for (;;) {
    DWORD r = MsgWaitForMultipleObjects(0, nullptr, FALSE, 250, QS_ALLINPUT);
    if (r == WAIT_OBJECT_0) {
      MSG msg;
      while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
      }
    }
    unsigned long long age = GetTickCount64() - g_heartbeat.load();
    probe::tickFromThread(age);
    // With the probe on, outlive a stalled script loop (that's what it watches).
    // Outlive a stalled script loop while something needs this thread: the
    // probe, or a Full Pause (this thread is what resumes the game).
    if (age > ((probe::enabled.load() || probe::watchdogArmed() || g_fullPause.load()) ? 3600000ull : 3000ull)) break;
  }
  if (g_hook) UnhookWindowsHookEx(g_hook);
  g_kbHookOn = false;
  if (g_kbHook) UnhookWindowsHookEx(g_kbHook);
  g_kbHook = nullptr;
  g_hook = nullptr;
  g_threadRunning = false;
  FreeLibraryAndExitThread(self, 0);
}

void ensureThread() {
  g_heartbeat = GetTickCount64();
  if (g_threadRunning.load()) return;
  HMODULE self = nullptr;
  // Without UNCHANGED_REFCOUNT: the thread owns this reference.
  if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                          reinterpret_cast<LPCSTR>(&MouseProc), &self))
    return;
  g_threadRunning = true;
  HANDLE t = CreateThread(nullptr, 0, HookThread, self, 0, nullptr);
  if (t) {
    CloseHandle(t);
  } else {
    g_threadRunning = false;
    FreeLibrary(self);
  }
}

float axis(SHORT v) {
  float f = float(v) / 32767.f;
  if (f < -1.f) f = -1.f;
  const float dz = 0.18f;
  if (fabsf(f) < dz) return 0.f;
  return (f > 0 ? f - dz : f + dz) / (1.f - dz);
}

bool isPadVk(DWORD k) { return k >= 0xC3 && k <= 0xDA; } // VK_GAMEPAD_*
} // namespace

void init() {
  if (HMODULE vh = GetModuleHandleW(L"ViceHook.dll"))
    g_getPad = reinterpret_cast<GetPadStateFn>(GetProcAddress(vh, "getPadState"));
  // Windows' own copy: the one beside the game is VISE's, which can hold buttons back.
  wchar_t sys[MAX_PATH] = L"";
  UINT len = GetSystemDirectoryW(sys, MAX_PATH - 20);
  if (len && len < MAX_PATH - 20) {
    HMODULE x = LoadLibraryW((std::wstring(sys) + L"\\xinput1_4.dll").c_str());
    if (x) g_xinput = reinterpret_cast<XInputGetStateFn>(GetProcAddress(x, "XInputGetState"));
  }
  ensureThread();
  hookLarpPad();
  hookSdlPad();
  game::log("input: pad via %s, mouse hook thread %s", g_xinput ? "XInput" : (g_getPad ? "getPadState" : "none"),
            g_threadRunning.load() ? "started" : "FAILED");
}

void onKeyboard(DWORD key, WORD, BYTE, BOOL, BOOL, BOOL, BOOL isUp) {
  if (key >= 256 || isPadVk(key)) return; // pad buttons come from the poll
  if (!isUp && !g_down[key]) ++g_presses[key];
  g_down[key] = !isUp;
}

void beginFrame() {
  ensureThread(); // heartbeat; restarts the hook thread after a long pause
  hookSdlPad();
  // Hand last frame's block requests to the hooks (renewed every frame).
  g_blockFlags = g_blockNext | g_blockStanding;
  g_blockAt = GetTickCount64();
  g_blockNext = 0;
  // Keys: from the keyboard hook when it runs, else ViceHook's handler. Never
  // both: one press seen a frame apart by each would count twice (a toggle
  // opening and closing again).
  bool fromHook = g_kbHookOn.load();
  for (int i = 0; i < 256; ++i) {
    int hookPresses = g_llPress[i].exchange(0);
    g_pressedNow[i] = fromHook ? hookPresses > 0 : g_presses[i] > 0;
    g_presses[i] = 0;
  }

  // Pad
  g_padPrev = g_pad.buttons;
  g_pad = Pad{};
  VhPad raw{};
  BOOL ok = FALSE;
  ok = readXInput(raw);
  if (isPengvin() && readWingPad(raw)) ok = TRUE;
  if (!ok && g_getPad) ok = g_getPad(&raw);
  if (ok && foreground()) {
    g_pad.connected = true;
    g_pad.buttons = raw.buttons;
    g_pad.lx = axis(raw.thumbLX);
    g_pad.ly = axis(raw.thumbLY);
    g_pad.rx = axis(raw.thumbRX);
    g_pad.ry = axis(raw.thumbRY);
    g_pad.lt = raw.leftTrigger / 255.f;
    g_pad.rt = raw.rightTrigger / 255.f;
  }

  // Mouse
  g_dx = float(g_mx.exchange(0));
  g_dy = float(g_my.exchange(0));
  g_dw = int(g_wheel.exchange(0));
  g_btnPressedNow = g_btnPress.exchange(0);
  g_curMovedNow = g_curMoved.exchange(false);
  if (g_pad.buttons || g_pad.lx || g_pad.ly || g_pad.rx || g_pad.ry || g_pad.lt > 0.2f || g_pad.rt > 0.2f) g_padUsed = true;
  else if (g_curMovedNow || g_btnPressedNow || fabsf(g_dx) + fabsf(g_dy) > 4.f) g_padUsed = false;
  else for (int i = 1; i < 256; ++i) if (g_pressedNow[i]) g_padUsed = false;
  if (g_capture.load() && foreground()) {
    HWND fg = GetForegroundWindow();
    RECT rc;
    RealPixels real;
    if (GetClientRect(fg, &rc)) {
      POINT c{(rc.right - rc.left) / 2, (rc.bottom - rc.top) / 2};
      ClientToScreen(fg, &c);
      g_setX = c.x;
      g_setY = c.y;
      SetCursorPos(c.x, c.y);
    }
  }
}

bool keyDown(int vk) {
  if (vk <= 0 || vk >= 256) return false;
  // The hook is told which side's key it was, never the plain code.
  if (g_kbHookOn.load()) {
    if (vk == VK_SHIFT) return keyDown(VK_LSHIFT) || keyDown(VK_RSHIFT);
    if (vk == VK_CONTROL) return keyDown(VK_LCONTROL) || keyDown(VK_RCONTROL);
    if (vk == VK_MENU) return keyDown(VK_LMENU) || keyDown(VK_RMENU);
  }
  return g_kbHookOn.load() ? (g_llDown[vk].load() && foreground()) : g_down[vk];
}
bool keyPressed(int vk) { return vk > 0 && vk < 256 && g_pressedNow[vk]; }

const Pad &pad() { return g_pad; }
bool padDown(WORD bit) { return (g_pad.buttons & bit) != 0; }
bool padPressed(WORD bit) { return (g_pad.buttons & bit) && !(g_padPrev & bit); }
bool padInUse() { return g_pad.connected && g_padUsed; }
bool gameInFront() { return foreground(); }

bool mouseHookAlive() { return g_alive.load(); }
bool reshadeOverlayOpen() { return g_overlayOpen.load(); }
void setReShadeOverlayOpen(bool open) { g_overlayOpen = open; }
void blockGame(unsigned what) { g_blockNext |= what; }
void setStandingBlock(unsigned what) {
  g_blockStanding = what;
  g_blockFlags = g_blockNext | what; // now, not from the next frame
  g_blockAt = GetTickCount64();
}
void keepAlive() {
  ensureThread();
  g_blockAt = GetTickCount64();
}

void shutdown() { rs::shutdown(); }

void setFullPause(bool active, int key1, int key2) {
  g_pauseKey1 = key1;
  g_pauseKey2 = key2;
  if (active) g_fullPauseReleased = false;
  g_fullPause = active;
}
bool fullPauseReleasedByKey() { return g_fullPauseReleased.exchange(false); }
float mouseDX() { return g_dx; }
float mouseDY() { return g_dy; }
int mouseWheel() { return g_dw / WHEEL_DELTA; }
void cursorFrame(bool want) {
  RECT rc;
  RealPixels real;
  if (want && foreground() && GetClientRect(GetForegroundWindow(), &rc) && rc.right > 0 && rc.bottom > 0) {
    if (!g_curW.load()) {
      g_curX = rc.right / 2;
      g_curY = rc.bottom / 2;
    }
    g_curW = rc.right;
    g_curH = rc.bottom;
    g_curAt = GetTickCount64();
    g_curOn = true;
  } else {
    g_curOn = false;
  }
}
bool cursorActive() { return g_curOn.load() && GetTickCount64() - g_curAt.load() < 500 && foreground(); }
void cursorPos(float &fx, float &fy) {
  long w = g_curW.load(), h = g_curH.load();
  fx = w > 0 ? float(g_curX.load()) / float(w) : 0.f;
  fy = h > 0 ? float(g_curY.load()) / float(h) : 0.f;
}
bool cursorMoved() { return g_curMovedNow; }
bool mouseDown(unsigned bit) { return (g_btnDown.load() & bit) != 0; }
bool mousePressed(unsigned bit) { return (g_btnPressedNow & bit) != 0; }
void setMouseCapture(bool on) {
  if (!on) { g_setX = LONG_MIN; g_setY = LONG_MIN; }
  g_capture = on;
}

} // namespace input
