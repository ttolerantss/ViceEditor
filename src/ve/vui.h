// ViceEditor - a small UI kit drawn the way GTA VI draws its menus.
//
// Drawing goes through VISE's in-game DX12 overlay (register_hud, ABI 1.10:
// rects, gradients, clip rects, RGBA canvases), so ViceEditor's screens sit in
// the game's own frame rather than in a window above it. Text is set in the
// game's own faces (GTA Art Deco: regular, bold, condensed bold, condensed
// heavy, monospaced) with DirectWrite and drawn as cached canvases; without the
// font files it falls back to VISE's own typeface.
//
// The look follows docs/ui-design-system (tokens.md, layout.md, components.md,
// motion-and-sound.md): ink #20202C panels as a 70%->100% vertical gradient,
// 3 px outline at 30%, transparent rows with a white focus gradient fading to
// 30% and dark ink text, pink (#FD8AB4) accent for sliders and active tabs,
// 8 px grid, 0.1-0.2 s motion on opacity and scale.
//
// Coordinates are a 1080-high virtual space (W() wide), scaled uniformly to the
// game's viewport. Build the frame on the script thread between beginFrame()
// and endFrame(); the overlay thread draws the last finished frame.
#pragma once
#include <cstdint>
#include <string>

namespace ve::vui {

// ---- Tokens ----
namespace col {
constexpr uint32_t Ink = 0x20202CFF;        // COLOR_BACKGROUND_DARK
constexpr uint32_t InkX = 0x16161FFF;       // BACKGROUND_XDARK (darker step)
constexpr uint32_t Text = 0xF9F9F9FF;       // TEXT_LIGHT_EMPHASIS_XHIGH
constexpr uint32_t TextHigh = 0xF2F2F2FF;
constexpr uint32_t TextMed = 0xBCC1C9FF;
constexpr uint32_t TextLow = 0x8B9099FF;
constexpr uint32_t TextDark = 0x1C1C26FF;   // text on light (focused rows)
constexpr uint32_t Accent = 0xFD8AB4FF;     // THEME_ACCENT_PRIMARY
constexpr uint32_t Focus = 0xFFFFFFFF;      // STATE_FOCUS
constexpr uint32_t Warning = 0xFFE35BFF;
constexpr uint32_t Negative = 0xFF3333FF;
constexpr uint32_t Rec = 0xE5484DFF;        // the recording dot
} // namespace col

inline uint32_t withAlpha(uint32_t rgba, float a) {
  a = a < 0 ? 0 : (a > 1 ? 1 : a);
  return (rgba & 0xFFFFFF00u) | uint32_t((rgba & 0xFF) * a);
}

enum class Font : uint8_t {
  Regular = 0,   // body, menu text           ($font12)
  Bold,          // emphasis, menu bold        ($font13)
  Condensed,     // headers, tabs, prompts     ($font11)
  Heavy,         // big headers                ($font11 heavy)
  Mono,          // timers, timecodes          ($font18)
  Script,        // signature / script         (rage_italic, font 7)
  Count
};

enum Align : uint8_t { Left = 0, Center = 1, Right = 2 };

// ---- Setup (plugin) ----
bool init();        // registers the HUD callback and loads the fonts
void shutdown();
bool fontsLoaded(); // the game faces were found in <mods>\ViceEditor\Fonts

// ---- Frame (script thread) ----
void beginFrame();
void endFrame();
float W();          // virtual width (1080 * aspect)
float H();          // 1080
float time();       // seconds, real time (for motion)

// ---- Primitives ----
void rect(float x, float y, float w, float h, uint32_t c, float rounding = 0);
void gradient(float x, float y, float w, float h, uint32_t c0, uint32_t c1, bool vertical);
void outline(float x, float y, float w, float h, uint32_t c, float thick = 1.5f, float rounding = 0);
void line(float x1, float y1, float x2, float y2, uint32_t c, float thick = 1.5f);
void pushClip(float x, float y, float w, float h);
void popClip();
// y is the top of the line box; px is the font size in virtual pixels.
void text(const std::string &s, float x, float y, Font f, float px, uint32_t c, Align a = Left);
float measure(const std::string &s, Font f, float px);
// Text cut to maxW with an ellipsis.
std::string fit(const std::string &s, Font f, float px, float maxW);

// ---- Components (docs/ui-design-system/components.md) ----
// Panel: ink gradient 70%->100%, 3 px outline at 30%.
void panel(float x, float y, float w, float h, float opacity = 1.0f);
// The pause-menu backdrop: ink, -79 deg gradient 100%@0.2 -> 80%.
void backdrop(float opacity = 1.0f);
// A list row: transparent at rest; focused = white gradient to 30% + 3 px light stroke.
// Returns the text colour to use on it.
uint32_t row(float x, float y, float w, float h, bool focused, bool enabled = true, float anim = 1.0f);
// A slider track (3 px, light 30%) with a pink fill; value 0..1.
void slider(float x, float y, float w, float value, bool focused);
// A divider (2 px, light 20%, fading right).
void divider(float x, float y, float w);
// Header tabs as in photo mode: icons/labels, the active one pink with an underline.
// maxW > 0: tighter spacing, then a smaller size, until the strip fits in maxW.
void tabStrip(float x, float y, const char *const *labels, int count, int active, float px = 22.0f, float maxW = 0,
              float *edges = nullptr); // edges: left and right of each label, for clicks
// A control hint ("SAVE PHOTO [X]"), right-aligned at (right, y); returns its width.
bool drawsInWindow(); // our own window: never part of a grabbed frame
float hint(float right, float y, const std::string &label, const std::string &glyph, bool enabled = true);
// A button glyph: a rounded key cap with its label (keyboard) or pad name.
float glyph(float x, float y, const std::string &label, float px = 18.0f, uint32_t c = col::Text);

} // namespace ve::vui
