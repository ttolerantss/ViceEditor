// Simple Camera (ViceHook) - keyboard, pad and mouse input.
//
// Keys come from ViceHook's keyboard handler: while a plugin blocks the game's
// input, GetAsyncKeyState answers "nothing pressed" to plugins too. Pad state is
// read from Windows' own XInput (every slot): ViceHook's getPadState only answers
// plugins ViceHook itself runs, so under VISE it always said "no controller".
// Mouse movement comes from a low-level mouse hook on our own thread, because
// the game has no mouse natives (it's an Xbox build; the runner turns the mouse
// into a stick). If the hook never sees motion, look() falls back to following
// the gameplay camera's rotation changes, as Kerosene does.
#pragma once
#include <windows.h>

namespace input {

void init(); // start the mouse hook thread (it stops itself when the loop stops)
void shutdown(); // DllMain detach: leave ReShade

// Keep keys / mouse buttons, motion and wheel from the game. Ask every frame;
// the block lapses half a second after the asking stops. Swallowed in the
// low-level hooks (larp reads raw input, which blockGameInput never touches);
// F-keys, Home/End/PgUp/PgDn/Insert/Delete, `, Esc, the numpad and Alt chords
// still reach the game and other tools. Off while ReShade's overlay is open.
// kBlockPad: larp's own XInputGetState reads (its import entry is patched)
// come back with no sticks, triggers or buttons but Start/Back; Simple Camera
// reads the pad past that, through ViceHook.
// kBlockMenu: Esc and the pad's Start and Back too, so the pause menu can't open.
enum : unsigned { kBlockKeys = 1, kBlockMouse = 2, kBlockPad = 4, kBlockMenu = 8 };
void blockGame(unsigned what);
// The same without asking every frame, until told otherwise (0). It still
// lapses half a second after the frames stop: a pause menu that did open must
// be able to hear Esc.
void setStandingBlock(unsigned what);
void keepAlive(); // during long work with no frames (loading): the block and the hooks stay
bool reshadeOverlayOpen();
void setReShadeOverlayOpen(bool open); // reshade_link.cpp
// Once per frame, before anything reads input.
void beginFrame();

// Keyboard handler for keyboardHandlerRegister.
void onKeyboard(DWORD key, WORD repeats, BYTE scanCode, BOOL isExtended,
                BOOL isWithAlt, BOOL wasDownBefore, BOOL isUpNow);

bool keyDown(int vk);
bool keyPressed(int vk); // went down this frame

// Pad, XInput layout. Sticks -1..1 with dead zone, triggers 0..1.
struct Pad {
  bool connected = false;
  WORD buttons = 0;
  float lx = 0, ly = 0, rx = 0, ry = 0, lt = 0, rt = 0;
};
const Pad &pad();
bool padDown(WORD bit);
bool padPressed(WORD bit);
bool padInUse(); // the controller was used after the keyboard and mouse: show its buttons

// Game window is in front (pad and mouse are only read then).
bool gameInFront();

// Mouse delta this frame in pixels (x right, y down) and wheel notches (+ up).
// Valid only while capture is on (see setMouseCapture).
bool mouseHookAlive();
float mouseDX();
float mouseDY();
int mouseWheel();
// While on, the cursor is held at the centre of the game window so motion is
// never stopped by a screen edge.
void setMouseCapture(bool on);

// A pointer for ViceEditor's menus. The real one can't move (the hook keeps
// mouse motion from the game, which stops it), so the hook moves this one.
// Ask every frame with cursorFrame(true); it lapses half a second after.
void cursorFrame(bool want);
bool cursorActive();
void cursorPos(float &fx, float &fy); // 0..1 across the game window
bool cursorMoved();                   // since the last frame
enum : unsigned { kLeft = 1, kRight = 2, kMiddle = 4 };
bool mouseDown(unsigned bit);
bool mousePressed(unsigned bit);      // went down this frame

// Full Pause: the game (and with it every script, Simple Camera's loop too) is
// paused. A low-level keyboard hook on the side thread watches for either key
// and asks the game to unpause; the script side finishes once it runs again.
void setFullPause(bool active, int key1, int key2);
bool fullPauseReleasedByKey(); // true once after a key released the pause

} // namespace input
