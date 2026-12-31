// ViceEditor - UI kit (see vui.h).
#include "vui.h"
#include "lang.h"
#include "gamefonts.h"
#include "input.h"
#include "paths.h"
#include "vise.h"

#include <windows.h>
#ifdef _WIN32
#include <d2d1.h>
#include <dwrite_3.h>
#include <wincodec.h>
#else
#include "linux/platform.h"
#include "stb_image.h"
#include "stb_truetype.h"
#include <memory>
extern "C" const uint8_t veIconSheet[], veIconSheetEnd[]; // linux/icons.S
#endif

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")

const vise_host_api_v1 *viseHost();
void hostLog(const char *fmt, ...);

namespace ve::vui {
namespace {

// ---- Display list ----------------------------------------------------------
enum class Op : uint8_t { Rect, Gradient, Outline, Line, Text, PushClip, PopClip, Icon, Image }; // Icon: align is which one; Image: str the file, c1 its stamp
struct Prim {
  Op op;
  Font font;
  uint8_t align;
  bool vertical;
  float x, y, w, h; // line: x1 y1 x2 y2; text: x y - px
  uint32_t c0, c1;
  float f;          // rounding / thickness
  std::wstring str;
};

std::mutex g_listLock;
std::vector<Prim> g_build, g_ready;
float g_aspect = 16.f / 9.f;  // written by the HUD thread
LARGE_INTEGER g_freq{}, g_t0{};
vise_handle_t g_hud{};

// ---- The menu background's icons: one texture sheet inside the .asi --------------
enum IconId : uint8_t { Stop, Next, Rewind, Previous, Pause, Play, Forward };
struct IconAt { short x, y, w; };
constexpr IconAt kIcons[] = { // as tools/icon_sheet.py laid them out
    {4, 4, 176}, {184, 4, 232}, {420, 4, 289}, {4, 184, 232}, {713, 4, 171}, {240, 184, 158}, {402, 184, 290}};
constexpr float kIconH = 176.f;
std::vector<uint8_t> g_sheet; // RGBA, straight alpha; read once at the start
UINT g_sheetW = 0, g_sheetH = 0;

#ifdef _WIN32
template <class T> void drop(T *&p) {
  if (p) p->Release();
  p = nullptr;
}

// Straight-alpha RGBA of a decoder's first frame.
bool pixelsOf(IWICImagingFactory *wic, IWICBitmapDecoder *dec, std::vector<uint8_t> &out, UINT &w, UINT &h) {
  IWICBitmapFrameDecode *frame = nullptr;
  IWICFormatConverter *conv = nullptr;
  bool ok = SUCCEEDED(dec->GetFrame(0, &frame)) && SUCCEEDED(wic->CreateFormatConverter(&conv)) &&
            SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0,
                                       WICBitmapPaletteTypeCustom)) &&
            SUCCEEDED(conv->GetSize(&w, &h)) && w && h && w <= 4096 && h <= 4096;
  if (ok) {
    out.resize(size_t(w) * h * 4);
    ok = SUCCEEDED(conv->CopyPixels(nullptr, w * 4, UINT(out.size()), out.data()));
  }
  if (!ok) out.clear();
  drop(conv);
  drop(frame);
  return ok;
}

bool readPicture(const std::wstring &file, std::vector<uint8_t> &out, UINT &w, UINT &h) {
  const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  IWICImagingFactory *wic = nullptr;
  IWICBitmapDecoder *dec = nullptr;
  bool ok = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) &&
            SUCCEEDED(wic->CreateDecoderFromFilename(file.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) &&
            pixelsOf(wic, dec, out, w, h);
  drop(dec);
  drop(wic);
  if (SUCCEEDED(co)) CoUninitialize();
  return ok;
}

void loadSheet() {
  HMODULE me = nullptr;
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     reinterpret_cast<LPCWSTR>(&loadSheet), &me);
  HRSRC res = FindResourceW(me, MAKEINTRESOURCEW(101), MAKEINTRESOURCEW(10)); // RCDATA
  HGLOBAL mem = res ? LoadResource(me, res) : nullptr;
  void *png = mem ? LockResource(mem) : nullptr;
  if (!png) {
    hostLog("ui: no icon sheet in this build");
    return;
  }
  const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  IWICImagingFactory *wic = nullptr;
  IWICStream *stream = nullptr;
  IWICBitmapDecoder *dec = nullptr;
  bool ok = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) &&
            SUCCEEDED(wic->CreateStream(&stream)) &&
            SUCCEEDED(stream->InitializeFromMemory(static_cast<BYTE *>(png), SizeofResource(me, res))) &&
            SUCCEEDED(wic->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnLoad, &dec)) &&
            pixelsOf(wic, dec, g_sheet, g_sheetW, g_sheetH);
  if (!ok) {
    g_sheet.clear();
    hostLog("ui: the icon sheet couldn't be read");
  }
  drop(dec);
  drop(stream);
  drop(wic);
  if (SUCCEEDED(co)) CoUninitialize();
}

#endif // _WIN32

std::wstring wide(const std::string &s) {
  int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), int(s.size()), nullptr, 0);
  std::wstring w(size_t(n > 0 ? n : 0), L'\0');
  if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), int(s.size()), w.data(), n);
  return w;
}

// ---- Fonts -----------------------------------------------------------------
const char *kFile[int(Font::Count)] = {"gta_art_deco_regular.ttf", "gta_art_deco_bold.ttf",
                                       "gta_art_deco_condensed_bold.ttf", "gta_art_deco_condensed_heavy.ttf",
                                       "gta_art_deco_condensed_bold_monospaced.ttf", "rage_italic.ttf"};
// Tracking per face, in em (typography.md: body -0.2/-0.1, condensed +0.5..+1.1 at 4K).
const float kTracking[int(Font::Count)] = {-0.002f, -0.002f, 0.012f, 0.012f, 0.0f, 0.0f};

#ifndef _WIN32
#include "linux/vui_linux.inc"
#else
std::mutex g_fontLock; // DirectWrite objects below
IDWriteFactory5 *g_dw = nullptr;
// One collection per face, asked for by the family / weight / style / stretch
// DirectWrite itself read from the face. Asking by our own names failed: it
// re-parses them ("Gta Art Deco Bold" is family "Gta Art Deco" at weight 700,
// "Rage Italic" is "Rage", italic), so every face but Regular fell back to Segoe UI.
struct FaceSlot {
  IDWriteFontCollection1 *coll = nullptr;
  std::wstring family;
  DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL;
  DWRITE_FONT_STYLE style = DWRITE_FONT_STYLE_NORMAL;
  DWRITE_FONT_STRETCH stretch = DWRITE_FONT_STRETCH_NORMAL;
};
FaceSlot g_face[int(Font::Count)];
bool g_haveFace[int(Font::Count)] = {};
bool g_fontsTried = false;
bool g_anyFace = false;

bool addFace(int i, IDWriteFontFile *file) {
  IDWriteFontSetBuilder1 *b = nullptr;
  IDWriteFontSet *set = nullptr;
  IDWriteFontCollection1 *coll = nullptr;
  bool ok = SUCCEEDED(g_dw->CreateFontSetBuilder(&b)) && SUCCEEDED(b->AddFontFile(file)) &&
            SUCCEEDED(b->CreateFontSet(&set)) && SUCCEEDED(g_dw->CreateFontCollectionFromFontSet(set, &coll)) &&
            coll->GetFontFamilyCount() > 0;
  if (ok) {
    IDWriteFontFamily1 *fam = nullptr;
    IDWriteLocalizedStrings *names = nullptr;
    IDWriteFont *font = nullptr;
    ok = SUCCEEDED(coll->GetFontFamily(0, &fam)) && SUCCEEDED(fam->GetFamilyNames(&names));
    if (ok) {
      wchar_t n[128] = L"";
      names->GetString(0, n, 128);
      g_face[i].family = n;
      for (UINT32 k = 0; k < fam->GetFontCount(); ++k) { // the face itself, not a simulated bold / oblique
        IDWriteFont *x = nullptr;
        if (FAILED(fam->GetFont(k, &x))) continue;
        if (x->GetSimulations() == DWRITE_FONT_SIMULATIONS_NONE) { font = x; break; }
        x->Release();
      }
      if (font) {
        g_face[i].weight = font->GetWeight();
        g_face[i].style = font->GetStyle();
        g_face[i].stretch = font->GetStretch();
        font->Release();
      }
    }
    if (names) names->Release();
    if (fam) fam->Release();
  }
  if (set) set->Release();
  if (b) b->Release();
  if (ok) {
    g_face[i].coll = coll;
    g_haveFace[i] = true;
    g_anyFace = true;
  } else if (coll) {
    coll->Release();
  }
  return ok;
}

void loadFonts() {
  if (g_fontsTried) return;
  g_fontsTried = true;
  if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory5),
                                 reinterpret_cast<IUnknown **>(&g_dw)))) {
    hostLog("ui: DirectWrite 3 unavailable; text uses VISE's typeface");
    return;
  }
  std::string dir = paths::sub("Fonts");
  int added = 0, fromGame = 0;
  // First choice: the faces rebuilt in memory from the game's own font library.
  std::vector<gamefonts::Face> faces;
  std::string why;
  IDWriteInMemoryFontFileLoader *mem = nullptr;
  if (gamefonts::load(faces, why, nullptr) && SUCCEEDED(g_dw->CreateInMemoryFontFileLoader(&mem)) &&
      SUCCEEDED(g_dw->RegisterFontFileLoader(mem))) {
    for (int i = 0; i < int(Font::Count); ++i) {
      std::string want = kFile[i];
      want = want.substr(0, want.size() - 4); // no ".ttf"
      for (const gamefonts::Face &f : faces) {
        if (f.name != want) continue;
        IDWriteFontFile *file = nullptr;
        // No owner: DirectWrite keeps its own copy of the bytes.
        if (SUCCEEDED(mem->CreateInMemoryFontFileReference(g_dw, f.ttf.data(), UINT32(f.ttf.size()), nullptr, &file)) &&
            addFace(i, file)) {
          ++added;
          ++fromGame;
        }
        if (file) file->Release();
        break;
      }
    }
    // The loader stays registered for the life of the factory.
  } else if (why.empty() && faces.empty()) {
    why = "DirectWrite in-memory fonts unavailable";
  }
  if (fromGame < int(Font::Count)) hostLog("ui: game fonts from data.rpf: %d (%s); trying %s", fromGame, why.c_str(), dir.c_str());
  for (int i = 0; i < int(Font::Count); ++i) {
    if (g_haveFace[i]) continue;
    std::wstring path = wide(dir + "\\" + kFile[i]);
    IDWriteFontFile *file = nullptr;
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
    if (SUCCEEDED(g_dw->CreateFontFileReference(path.c_str(), nullptr, &file)) && addFace(i, file)) ++added;
    if (file) file->Release();
  }
  hostLog("ui: %d of %d game faces loaded (%d from the game's data.rpf)", added, int(Font::Count), fromGame);
  for (int i = 0; i < int(Font::Count); ++i)
    if (g_haveFace[i])
      hostLog("ui: face %d = '%ls' weight %d style %d stretch %d", i, g_face[i].family.c_str(), int(g_face[i].weight),
              int(g_face[i].style), int(g_face[i].stretch));
}

// A text layout in a face at px (caller releases). Falls back to Segoe UI.
IDWriteTextLayout *layout(const std::wstring &s, Font f, float px) {
  if (!g_dw) return nullptr;
  int fi = int(f);
  bool game = g_haveFace[fi];
  const FaceSlot &fs = g_face[fi];
  IDWriteTextFormat *fmt = nullptr;
  if (FAILED(g_dw->CreateTextFormat(game ? fs.family.c_str() : L"Segoe UI", game ? fs.coll : nullptr,
                                    game ? fs.weight
                                         : (f == Font::Regular ? DWRITE_FONT_WEIGHT_NORMAL : DWRITE_FONT_WEIGHT_SEMI_BOLD),
                                    game ? fs.style : (f == Font::Script ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL),
                                    game ? fs.stretch
                                         : (f == Font::Regular || f == Font::Bold || f == Font::Script
                                                ? DWRITE_FONT_STRETCH_NORMAL
                                                : DWRITE_FONT_STRETCH_CONDENSED),
                                    px, L"en-us", &fmt)))
    return nullptr;
  fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
  IDWriteTextLayout *lay = nullptr;
  g_dw->CreateTextLayout(s.c_str(), UINT32(s.size()), fmt, 100000.f, px * 2.f, &lay);
  fmt->Release();
  if (!lay) return nullptr;
  IDWriteTextLayout1 *l1 = nullptr;
  if (game && kTracking[fi] != 0 && SUCCEEDED(lay->QueryInterface(__uuidof(IDWriteTextLayout1),
                                                                   reinterpret_cast<void **>(&l1)))) {
    float tr = kTracking[fi] * px;
    l1->SetCharacterSpacing(tr * 0.5f, tr * 0.5f, 0, DWRITE_TEXT_RANGE{0, UINT32(s.size())});
    l1->Release();
  }
  return lay;
}

float measureLocked(const std::wstring &s, Font f, float px) {
  IDWriteTextLayout *lay = layout(s, f, px);
  if (!lay) return float(s.size()) * px * 0.5f;
  DWRITE_TEXT_METRICS m{};
  lay->GetMetrics(&m);
  lay->Release();
  return m.widthIncludingTrailingWhitespace;
}

// ---- Text canvases (HUD thread) -------------------------------------------
struct Glyphs {
  uint32_t canvas = 0;
  int w = 0, h = 0;     // device pixels
  float baseline = 0;   // device pixels from the top
  uint64_t lastUse = 0;
};
std::unordered_map<std::wstring, Glyphs> g_cache;
uint64_t g_frame = 0;
ID2D1Factory *g_d2d = nullptr;
ID2D1DCRenderTarget *g_rt = nullptr;
HDC g_mem = nullptr;
HBITMAP g_dib = nullptr;
void *g_bits = nullptr;
int g_dibW = 0, g_dibH = 0;
std::vector<uint8_t> g_rgba;
constexpr size_t kMaxCanvases = 384;

bool ensureTarget(int w, int h) {
  if (!g_d2d && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &g_d2d))) return false;
  if (!g_rt) {
    auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
                                              D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(g_d2d->CreateDCRenderTarget(&props, &g_rt))) return false;
    g_rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    g_mem = CreateCompatibleDC(nullptr);
  }
  if (w > g_dibW || h > g_dibH) {
    if (g_dib) DeleteObject(g_dib);
    g_dibW = std::max(w, g_dibW);
    g_dibH = std::max(h, g_dibH);
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), g_dibW, -g_dibH, 1, 32, BI_RGB};
    g_dib = CreateDIBSection(g_mem, &bi, DIB_RGB_COLORS, &g_bits, nullptr, 0);
    if (!g_dib) return false;
    SelectObject(g_mem, g_dib);
  }
  return true;
}

// White text with coverage in alpha, as a canvas the overlay can tint.
Glyphs *glyphsFor(const vise_draw_api_v1 *d, const std::wstring &s, Font f, float devPx) {
  wchar_t key[24];
  swprintf(key, 24, L"%d|%d|", int(f), int(devPx * 4.f + 0.5f));
  std::wstring k = key + s;
  auto it = g_cache.find(k);
  if (it != g_cache.end()) {
    it->second.lastUse = g_frame;
    return &it->second;
  }
  std::lock_guard<std::mutex> lock(g_fontLock);
  IDWriteTextLayout *lay = layout(s, f, devPx);
  if (!lay) return nullptr;
  DWRITE_TEXT_METRICS m{};
  lay->GetMetrics(&m);
  DWRITE_LINE_METRICS lm{};
  UINT32 lines = 0;
  lay->GetLineMetrics(&lm, 1, &lines);
  int w = int(std::ceil(m.widthIncludingTrailingWhitespace)) + 4, h = int(std::ceil(m.height)) + 2;
  if (w < 2 || h < 2 || w > 4096 || h > 1024 || !ensureTarget(w, h)) {
    lay->Release();
    return nullptr;
  }
  RECT all{0, 0, w, h};
  g_rt->BindDC(g_mem, &all);
  g_rt->BeginDraw();
  g_rt->Clear(D2D1::ColorF(0, 0, 0, 0));
  ID2D1SolidColorBrush *brush = nullptr;
  g_rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &brush);
  if (brush) {
    g_rt->DrawTextLayout(D2D1::Point2F(2.f, 1.f), lay, brush);
    brush->Release();
  }
  g_rt->EndDraw();
  lay->Release();
  GdiFlush();

  g_rgba.resize(size_t(w) * h * 4);
  const uint8_t *src = static_cast<const uint8_t *>(g_bits);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      const uint8_t *p = src + (size_t(y) * g_dibW + x) * 4;
      uint8_t *o = &g_rgba[(size_t(y) * w + x) * 4];
      o[0] = o[1] = o[2] = 255;
      o[3] = p[3]; // white premultiplied: alpha is the coverage
    }
  // Room for the new canvas: drop the least recently used ones.
  if (g_cache.size() >= kMaxCanvases) {
    std::vector<std::pair<uint64_t, std::wstring>> ages;
    for (auto &e : g_cache) ages.push_back({e.second.lastUse, e.first});
    std::sort(ages.begin(), ages.end());
    for (size_t i = 0; i < ages.size() / 4; ++i) {
      d->destroy_canvas(d->ctx, g_cache[ages[i].second].canvas);
      g_cache.erase(ages[i].second);
    }
  }
  Glyphs g;
  g.canvas = d->create_canvas(d->ctx, uint32_t(w), uint32_t(h));
  if (!g.canvas) return nullptr;
  d->update_canvas(d->ctx, g.canvas, g_rgba.data(), g_rgba.size(), uint32_t(w) * 4);
  g.w = w;
  g.h = h;
  g.baseline = lm.baseline + 1.f;
  g.lastUse = g_frame;
  return &(g_cache[k] = g);
}

inline void rgbaF(uint32_t c, float &r, float &g, float &b, float &a) {
  r = ((c >> 24) & 255) / 255.f;
  g = ((c >> 16) & 255) / 255.f;
  b = ((c >> 8) & 255) / 255.f;
  a = (c & 255) / 255.f;
}

// Pictures on screen lately, by file. Only the thread that draws touches this.
struct Picture {
  uint32_t stamp = 0, canvas = 0;
  ID2D1Bitmap *bmp = nullptr;
  uint64_t used = 0;
};
std::unordered_map<std::wstring, Picture> g_pictures;
uint64_t g_pictureUse = 0;
constexpr size_t kMaxPictures = 24;
int g_pictureReads = 0; // this frame: a list opening mustn't stop the drawing for ten files

void freePicture(Picture &p, const vise_draw_api_v1 *d) {
  drop(p.bmp);
  if (p.canvas && d) d->destroy_canvas(d->ctx, p.canvas);
  p.canvas = 0;
}
void freePictures(const vise_draw_api_v1 *d) {
  for (auto &e : g_pictures) freePicture(e.second, d);
  g_pictures.clear();
}

// One of rt (our window) and d (VISE's overlay) is given. False: not read yet.
bool pictureFor(const std::wstring &file, uint32_t stamp, ID2D1RenderTarget *rt, const vise_draw_api_v1 *d, Picture &out) {
  auto it = g_pictures.find(file);
  if (it == g_pictures.end() || it->second.stamp != stamp) {
    if (g_pictureReads >= 2) return false;
    ++g_pictureReads;
    if (it != g_pictures.end()) freePicture(it->second, d);
    else if (g_pictures.size() >= kMaxPictures) {
      auto old = g_pictures.begin();
      for (auto i = g_pictures.begin(); i != g_pictures.end(); ++i)
        if (i->second.used < old->second.used) old = i;
      freePicture(old->second, d);
      g_pictures.erase(old);
    }
    Picture &p = g_pictures[file];
    p.stamp = stamp; // a file that can't be read isn't tried again until it changes
    std::vector<uint8_t> px;
    UINT w = 0, h = 0;
    if (readPicture(file, px, w, h)) {
      if (rt) {
        for (size_t i = 0; i < px.size(); i += 4) std::swap(px[i], px[i + 2]); // no transparency in a JPEG
        rt->CreateBitmap(D2D1::SizeU(w, h), px.data(), w * 4,
                         D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)), &p.bmp);
      } else if ((p.canvas = d->create_canvas(d->ctx, w, h)) != 0) {
        d->update_canvas(d->ctx, p.canvas, px.data(), px.size(), w * 4);
      }
    }
    it = g_pictures.find(file);
  }
  it->second.used = ++g_pictureUse;
  out = it->second;
  return true;
}

bool hasImage(const std::vector<Prim> &list) {
  for (const Prim &p : list)
    if (p.op == Op::Image) return true;
  return false;
}

bool hasCanvases(const vise_draw_api_v1 *d) {
  return d->size >= offsetof(vise_draw_api_v1, destroy_canvas) + sizeof(void *);
}
bool hasTextPx(const vise_draw_api_v1 *d) {
  return d->size >= offsetof(vise_draw_api_v1, measure_text_px) + sizeof(void *);
}

// Which backend draws: our own layered window (default; works when VISE runs in
// frame-generation safe mode, where plugin HUD drawing never reaches the
// screen), or VISE's in-game DX12 overlay (UiBackend=1 in ViceEditor.ini).
std::atomic<bool> g_useWindow{true};

void VISE_CALL onHud(void *, const vise_draw_api_v1 *d) {
  if (g_useWindow.load()) return;
  if (!d || d->viewport_height < 64) return;
  ++g_frame;
  g_aspect = d->viewport_width / d->viewport_height;
  std::vector<Prim> list;
  {
    std::lock_guard<std::mutex> lock(g_listLock);
    list = g_ready;
  }
  const bool canvases = hasCanvases(d);
  g_pictureReads = 0;
  if (!g_pictures.empty() && canvases && !hasImage(list)) freePictures(d);
  if (list.empty()) return;
  const float s = d->viewport_height / 1080.f; // virtual -> device
  float r, g, b, a, r1, g1, b1, a1;
  for (const Prim &p : list) {
    switch (p.op) {
    case Op::Rect:
      rgbaF(p.c0, r, g, b, a);
      d->draw_rect(d->ctx, p.x * s, p.y * s, p.w * s, p.h * s, r, g, b, a, p.f * s);
      break;
    case Op::Gradient:
      rgbaF(p.c0, r, g, b, a);
      rgbaF(p.c1, r1, g1, b1, a1);
      if (canvases)
        d->draw_rect_gradient(d->ctx, p.x * s, p.y * s, p.w * s, p.h * s, r, g, b, a, r1, g1, b1, a1,
                              p.vertical ? VISE_GRADIENT_VERTICAL : VISE_GRADIENT_HORIZONTAL);
      else
        d->draw_rect(d->ctx, p.x * s, p.y * s, p.w * s, p.h * s, r, g, b, (a + a1) * 0.5f, 0);
      break;
    case Op::Outline:
      rgbaF(p.c0, r, g, b, a);
      d->draw_rect_outline(d->ctx, p.x * s, p.y * s, p.w * s, p.h * s, r, g, b, a, p.f * s, p.c1 / 100.f * s);
      break;
    case Op::Line:
      rgbaF(p.c0, r, g, b, a);
      d->draw_line(d->ctx, p.x * s, p.y * s, p.w * s, p.h * s, r, g, b, a, p.f * s);
      break;
    case Op::PushClip:
      if (canvases) d->push_clip_rect(d->ctx, p.x * s, p.y * s, p.w * s, p.h * s);
      break;
    case Op::PopClip:
      if (canvases) d->pop_clip_rect(d->ctx);
      break;
    case Op::Image: {
      Picture pic;
      if (canvases && pictureFor(p.str, p.c1, nullptr, d, pic) && pic.canvas)
        d->draw_canvas(d->ctx, pic.canvas, p.x * s, p.y * s, p.w * s, p.h * s, 1.f, 1.f, 1.f, p.f);
      break;
    }
    case Op::Icon: { // no part of a canvas can be drawn: the whole sheet, clipped to the icon
      static uint32_t s_sheet = 0;
      if (!canvases || g_sheet.empty()) break;
      if (!s_sheet && (s_sheet = d->create_canvas(d->ctx, g_sheetW, g_sheetH)) != 0)
        d->update_canvas(d->ctx, s_sheet, g_sheet.data(), g_sheet.size(), g_sheetW * 4);
      if (!s_sheet) break;
      const IconAt &i = kIcons[p.align];
      const float k = p.h * s / kIconH;
      d->push_clip_rect(d->ctx, p.x * s, p.y * s, p.w * s, p.h * s);
      d->draw_canvas(d->ctx, s_sheet, p.x * s - i.x * k, p.y * s - i.y * k, g_sheetW * k, g_sheetH * k, 1.f, 1.f, 1.f, p.f);
      d->pop_clip_rect(d->ctx);
      break;
    }
    case Op::Text: {
      rgbaF(p.c0, r, g, b, a);
      float devPx = p.h * s;
      Glyphs *gl = canvases ? glyphsFor(d, p.str, p.font, devPx) : nullptr;
      if (gl) {
        float x = p.x * s - 2.f;
        if (p.align == Center) x -= (gl->w - 4) * 0.5f;
        else if (p.align == Right) x -= float(gl->w - 4);
        d->draw_canvas(d->ctx, gl->canvas, std::floor(x), std::floor(p.y * s - 1.f), float(gl->w), float(gl->h), r,
                       g, b, a);
      } else {
        // VISE's typeface: no canvases on this host, or no DirectWrite.
        std::string u8;
        int n = WideCharToMultiByte(CP_UTF8, 0, p.str.c_str(), int(p.str.size()), nullptr, 0, nullptr, nullptr);
        u8.resize(size_t(n > 0 ? n : 0));
        if (n > 0) WideCharToMultiByte(CP_UTF8, 0, p.str.c_str(), int(p.str.size()), u8.data(), n, nullptr, nullptr);
        vise_str_view_t v{u8.c_str(), u8.size()};
        int32_t al = p.align == Center ? VISE_TEXT_ALIGN_CENTER : (p.align == Right ? VISE_TEXT_ALIGN_RIGHT : 0);
        int32_t weight = p.font == Font::Regular ? VISE_TEXT_WEIGHT_REGULAR : VISE_TEXT_WEIGHT_BOLD;
        if (hasTextPx(d)) d->draw_text_px(d->ctx, p.x * s, p.y * s, v, devPx, weight, r, g, b, a, al);
        else d->draw_text(d->ctx, p.x * s, p.y * s, v, devPx / 16.f, r, g, b, a, al);
      }
      break;
    }
    }
  }
}

// ---- Layered-window backend ----------------------------------------------------
// A click-through, topmost, layered window over the game window (the approach
// of Simple Camera's / ViceHook's overlay, MIT), painted with Direct2D into a
// premultiplied DIB and shown with UpdateLayeredWindow. Being its own window it
// is never in the game's back buffer, so exports never contain the editor.
HANDLE g_wake = nullptr;
std::atomic<bool> g_dirty{false};
constexpr wchar_t kWndClass[] = L"ViceEditorOverlay";

HWND findGameWindow() {
  struct Best {
    HWND hwnd;
    long area;
  } best{nullptr, 0};
  EnumWindows(
      [](HWND h, LPARAM lp) -> BOOL {
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid != GetCurrentProcessId() || !IsWindowVisible(h)) return TRUE;
        LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
        if (ex & (WS_EX_LAYERED | WS_EX_TOOLWINDOW)) return TRUE; // overlays, ours and others'
        wchar_t cls[64];
        GetClassNameW(h, cls, 64);
        if (wcscmp(cls, L"ConsoleWindowClass") == 0) return TRUE;
        RECT r;
        GetClientRect(h, &r);
        long area = (r.right - r.left) * (r.bottom - r.top);
        auto b = reinterpret_cast<Best *>(lp);
        if (area > b->area) *b = {h, area};
        return TRUE;
      },
      reinterpret_cast<LPARAM>(&best));
  return best.hwnd;
}

D2D1_COLOR_F d2dColour(uint32_t c) {
  return D2D1::ColorF(((c >> 24) & 255) / 255.f, ((c >> 16) & 255) / 255.f, ((c >> 8) & 255) / 255.f, (c & 255) / 255.f);
}

// The sheet on the target the window paints into (dropped along with it).
ID2D1Bitmap *g_sheetBmp = nullptr;
ID2D1Bitmap *sheetOn(ID2D1RenderTarget *rt) {
  if (g_sheetBmp || g_sheet.empty()) return g_sheetBmp;
  std::vector<uint8_t> px(g_sheet.size()); // premultiplied BGRA
  for (size_t i = 0; i < px.size(); i += 4) {
    const uint8_t *c = &g_sheet[i];
    for (int k = 0; k < 3; ++k) px[i + k] = uint8_t(c[2 - k] * c[3] / 255);
    px[i + 3] = c[3];
  }
  rt->CreateBitmap(D2D1::SizeU(g_sheetW, g_sheetH), px.data(), g_sheetW * 4,
                   D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)), &g_sheetBmp);
  return g_sheetBmp;
}

void paintList(ID2D1RenderTarget *rt, const std::vector<Prim> &list, float s) {
  rt->Clear(D2D1::ColorF(0, 0, 0, 0));
  ID2D1SolidColorBrush *brush = nullptr;
  rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &brush);
  if (!brush) return;
  int clips = 0;
  g_pictureReads = 0;
  if (!g_pictures.empty() && !hasImage(list)) freePictures(nullptr);
  for (const Prim &p : list) {
    D2D1_RECT_F r = D2D1::RectF(p.x * s, p.y * s, (p.x + p.w) * s, (p.y + p.h) * s);
    switch (p.op) {
    case Op::Rect:
      brush->SetColor(d2dColour(p.c0));
      if (p.f > 0) rt->FillRoundedRectangle(D2D1::RoundedRect(r, p.f * s, p.f * s), brush);
      else rt->FillRectangle(r, brush);
      break;
    case Op::Gradient: {
      D2D1_GRADIENT_STOP stops[2] = {{0.f, d2dColour(p.c0)}, {1.f, d2dColour(p.c1)}};
      ID2D1GradientStopCollection *sc = nullptr;
      ID2D1LinearGradientBrush *gb = nullptr;
      if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 2, &sc))) {
        D2D1_POINT_2F a = D2D1::Point2F(r.left, r.top);
        D2D1_POINT_2F b = p.vertical ? D2D1::Point2F(r.left, r.bottom) : D2D1::Point2F(r.right, r.top);
        if (SUCCEEDED(rt->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(a, b), sc, &gb))) {
          rt->FillRectangle(r, gb);
          gb->Release();
        }
        sc->Release();
      }
      break;
    }
    case Op::Outline: {
      brush->SetColor(d2dColour(p.c0));
      float t = p.c1 / 100.f * s;
      if (p.f > 0) rt->DrawRoundedRectangle(D2D1::RoundedRect(r, p.f * s, p.f * s), brush, t);
      else rt->DrawRectangle(r, brush, t);
      break;
    }
    case Op::Line:
      brush->SetColor(d2dColour(p.c0));
      rt->DrawLine(D2D1::Point2F(p.x * s, p.y * s), D2D1::Point2F(p.w * s, p.h * s), brush, p.f * s);
      break;
    case Op::PushClip:
      rt->PushAxisAlignedClip(r, D2D1_ANTIALIAS_MODE_ALIASED);
      ++clips;
      break;
    case Op::PopClip:
      if (clips > 0) {
        rt->PopAxisAlignedClip();
        --clips;
      }
      break;
    case Op::Image: {
      Picture pic;
      if (!pictureFor(p.str, p.c1, rt, nullptr, pic)) g_dirty = true; // the rest on the next repaint
      else if (pic.bmp) rt->DrawBitmap(pic.bmp, r, p.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
      break;
    }
    case Op::Icon:
      if (ID2D1Bitmap *b = sheetOn(rt)) {
        const IconAt &i = kIcons[p.align];
        D2D1_RECT_F from = D2D1::RectF(i.x, i.y, float(i.x + i.w), i.y + kIconH);
        rt->DrawBitmap(b, r, p.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, from);
      }
      break;
    case Op::Text: {
      float devPx = p.h * s;
      std::lock_guard<std::mutex> lock(g_fontLock);
      IDWriteTextLayout *lay = layout(p.str, p.font, devPx);
      if (!lay) break;
      float x = p.x * s;
      if (p.align != Left) {
        DWRITE_TEXT_METRICS m{};
        lay->GetMetrics(&m);
        x -= p.align == Center ? m.widthIncludingTrailingWhitespace * 0.5f : m.widthIncludingTrailingWhitespace;
      }
      brush->SetColor(d2dColour(p.c0));
      rt->DrawTextLayout(D2D1::Point2F(std::floor(x), std::floor(p.y * s)), lay, brush);
      lay->Release();
      break;
    }
    }
  }
  while (clips-- > 0) rt->PopAxisAlignedClip();
  brush->Release();
}

DWORD WINAPI windowThread(void *) {
  WNDCLASSW wc{};
  wc.lpfnWndProc = DefWindowProcW;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = kWndClass;
  RegisterClassW(&wc);
  ID2D1Factory *d2d = nullptr;
  if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2d))) {
    hostLog("ui: Direct2D unavailable, the editor can't show");
    return 0;
  }
  auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
                                            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
  ID2D1DCRenderTarget *rt = nullptr;
  if (FAILED(d2d->CreateDCRenderTarget(&props, &rt))) {
    hostLog("ui: no Direct2D DC target, the editor can't show");
    return 0;
  }
  rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
  HWND wnd = nullptr, owner = nullptr;
  HDC mem = CreateCompatibleDC(nullptr);
  HBITMAP dib = nullptr;
  int dibW = 0, dibH = 0;
  bool shown = false;
  POINT lastOrg{};
  std::vector<Prim> list;
  ULONGLONG lastPaint = 0;
  for (;;) {
    WaitForSingleObject(g_wake, 100);
    MSG m;
    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
    if (!owner || !IsWindow(owner)) {
      owner = findGameWindow();
      if (wnd) DestroyWindow(wnd);
      wnd = nullptr;
      shown = false;
      if (!owner) continue;
      wnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
                            kWndClass, L"Vice Editor", WS_POPUP, 0, 0, 1, 1, owner, nullptr, wc.hInstance, nullptr);
      hostLog("ui: drawing in a window over %p", owner);
    }
    RECT cr;
    GetClientRect(owner, &cr);
    int w = cr.right, h = cr.bottom;
    if (w > 0 && h > 0) g_aspect = float(w) / float(h);
    bool dirty = g_dirty.exchange(false);
    if (dirty) {
      std::lock_guard<std::mutex> lock(g_listLock);
      list = g_ready;
    }
    if (list.empty() || IsIconic(owner) || GetForegroundWindow() != owner || w <= 0 || h <= 0) {
      if (shown) ShowWindow(wnd, SW_HIDE);
      shown = false;
      if (dirty) g_dirty = false;
      if (list.empty() && !g_pictures.empty()) freePictures(nullptr);
      continue;
    }
    POINT org{0, 0};
    ClientToScreen(owner, &org);
    bool moved = org.x != lastOrg.x || org.y != lastOrg.y || w != dibW || h != dibH;
    lastOrg = org;
    if (!dirty && shown && !moved) continue;
    // At most ~40 repaints a second: the picture is software-drawn.
    ULONGLONG now = GetTickCount64();
    if (now - lastPaint < 25) Sleep(DWORD(25 - (now - lastPaint)));
    if (w != dibW || h != dibH) {
      if (dib) DeleteObject(dib);
      BITMAPINFO bi{};
      bi.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB};
      void *bits = nullptr;
      dib = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
      if (!dib) continue;
      SelectObject(mem, dib);
      dibW = w;
      dibH = h;
    }
    RECT all{0, 0, w, h};
    rt->BindDC(mem, &all);
    rt->BeginDraw();
    paintList(rt, list, float(h) / 1080.f);
    if (rt->EndDraw() == D2DERR_RECREATE_TARGET) {
      drop(g_sheetBmp);
      freePictures(nullptr);
      rt->Release();
      rt = nullptr;
      if (FAILED(d2d->CreateDCRenderTarget(&props, &rt))) return 0;
      rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
      continue;
    }
    lastPaint = GetTickCount64();
    POINT src{0, 0};
    SIZE size{w, h};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(wnd, nullptr, &org, &size, mem, &src, 0, &blend, ULW_ALPHA);
    if (!shown) ShowWindow(wnd, SW_SHOWNOACTIVATE);
    shown = true;
  }
}

#endif // _WIN32

void push(Prim p) { g_build.push_back(std::move(p)); }

} // namespace

// ---- Setup -----------------------------------------------------------------
bool init() {
  QueryPerformanceFrequency(&g_freq);
  QueryPerformanceCounter(&g_t0);
  {
    std::lock_guard<std::mutex> lock(g_fontLock);
    loadFonts();
  }
  loadSheet();
#ifdef _WIN32
  g_useWindow = paths::iniInt("UiBackend", 0) != 1;
#endif
  if (g_useWindow.load()) {
    g_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (HANDLE t = CreateThread(nullptr, 0, windowThread, nullptr, 0, nullptr)) CloseHandle(t);
    return true;
  }
  const vise_host_api_v1 *host = viseHost();
  if (!host || !host->register_hud) {
    hostLog("ui: VISE has no HUD drawing here; the editor can't show");
    return false;
  }
  if (host->register_hud(host->ctx, onHud, nullptr, &g_hud) != VISE_OK) {
    hostLog("ui: register_hud refused");
    return false;
  }
  return true;
}

void shutdown() {
  const vise_host_api_v1 *host = viseHost();
  if (host && host->unregister_hud && g_hud.id) host->unregister_hud(host->ctx, g_hud);
  g_hud = {};
}

bool fontsLoaded() { return g_anyFace; }

// ---- Frame -----------------------------------------------------------------
void beginFrame() { g_build.clear(); }
void endFrame() {
#ifndef _WIN32
  lnx::drawToasts();
#endif
  {
    std::lock_guard<std::mutex> lock(g_listLock);
    g_ready.swap(g_build);
  }
  g_dirty = true;
  if (g_wake) SetEvent(g_wake);
}
float W() { return 1080.f * g_aspect; }
float H() { return 1080.f; }
float time() {
  LARGE_INTEGER t;
  QueryPerformanceCounter(&t);
  return float(double(t.QuadPart - g_t0.QuadPart) / double(g_freq.QuadPart ? g_freq.QuadPart : 1));
}

// ---- Primitives --------------------------------------------------------------
void rect(float x, float y, float w, float h, uint32_t c, float rounding) {
  if ((c & 0xFF) == 0 || w <= 0 || h <= 0) return;
  push({Op::Rect, Font::Regular, 0, false, x, y, w, h, c, 0, rounding, {}});
}
void gradient(float x, float y, float w, float h, uint32_t c0, uint32_t c1, bool vertical) {
  if (((c0 | c1) & 0xFF) == 0) return;
  push({Op::Gradient, Font::Regular, 0, vertical, x, y, w, h, c0, c1, 0, {}});
}
void outline(float x, float y, float w, float h, uint32_t c, float thick, float rounding) {
  push({Op::Outline, Font::Regular, 0, false, x, y, w, h, c, uint32_t(thick * 100.f), rounding, {}});
}
void line(float x1, float y1, float x2, float y2, uint32_t c, float thick) {
  push({Op::Line, Font::Regular, 0, false, x1, y1, x2, y2, c, 0, thick, {}});
}
void image(const std::string &file, uint32_t stamp, float x, float y, float w, float h, float o) {
  if (file.empty() || !stamp || o <= 0.f) return;
  std::wstring name; // paths here are in the system's own code page
  int n = MultiByteToWideChar(CP_ACP, 0, file.c_str(), int(file.size()), nullptr, 0);
  name.resize(size_t(n > 0 ? n : 0));
  if (n > 0) MultiByteToWideChar(CP_ACP, 0, file.c_str(), int(file.size()), name.data(), n);
  push({Op::Image, Font::Regular, 0, false, x, y, w, h, 0, stamp, o, std::move(name)});
}
void playIcon(float cx, float cy, float h, float o) {
  const float w = h * kIcons[Play].w / kIconH;
  push({Op::Icon, Font::Regular, uint8_t(Play), false, cx - w * 0.5f, cy - h * 0.5f, w, h, 0, 0, o, {}});
}
void pushClip(float x, float y, float w, float h) { push({Op::PushClip, Font::Regular, 0, false, x, y, w, h, 0, 0, 0, {}}); }
void popClip() { push({Op::PopClip, Font::Regular, 0, false, 0, 0, 0, 0, 0, 0, 0, {}}); }
void text(const std::string &s, float x, float y, Font f, float px, uint32_t c, Align a) {
  if (s.empty() || (c & 0xFF) == 0) return;
  push({Op::Text, f, uint8_t(a), false, x, y, 0, px, c, 0, 0, wide(s)});
}
float measure(const std::string &s, Font f, float px) {
  std::lock_guard<std::mutex> lock(g_fontLock);
  return measureLocked(wide(s), f, px);
}
std::string fit(const std::string &s, Font f, float px, float maxW) {
  if (measure(s, f, px) <= maxW) return s;
  std::string t = s;
  while (!t.empty()) {
    t.pop_back();
    while (!t.empty() && (uint8_t(t.back()) & 0xC0) == 0x80) t.pop_back(); // whole UTF-8 characters
    if (measure(t + "\xE2\x80\xA6", f, px) <= maxW) return t + "\xE2\x80\xA6";
  }
  return t;
}

// ---- Components --------------------------------------------------------------
void panel(float x, float y, float w, float h, float o) {
  gradient(x, y, w, h, withAlpha(col::Ink, 0.70f * o), withAlpha(col::Ink, 1.0f * o), true);
  outline(x - 1, y - 1, w + 2, h + 2, withAlpha(col::Ink, 0.30f * o), 1.5f);
}

void backdrop(float o) {
  // The game's 80% ink sits on a blurred scene; this window can't blur what's
  // under it, so the menus use solid ink (a faint lift at the bottom keeps the gradient's look).
  rect(0, 0, W(), H(), withAlpha(col::Ink, o));
  gradient(0, H() * 0.2f, W(), H() * 0.8f, withAlpha(0x2A2A2AFFu, 0.f), withAlpha(0x2A2A2AFFu, 0.35f * o), true);
  // Playback icons scattered over it, barely there, as in the Rockstar Editor's menus.
  struct Accent { IconId icon; float x, y; }; // top left, on a 1920 wide screen
  static const Accent kAccents[] = {
      {Previous, 130, -36}, {Play, 676, -26},     {Pause, 842, 84},    {Previous, 1194, 83}, {Play, 1416, 36},
      {Play, 1674, 106},    {Play, 8, 109},       {Forward, 1009, 124}, {Rewind, 1417, 178}, {Pause, -5, 204},
      {Forward, 160, 243},  {Stop, 470, 185},     {Play, -50, 308},    {Next, 157, 390},     {Play, 537, 334},
      {Play, 925, 225},     {Pause, 1400, 334},   {Stop, 989, 436},    {Play, 1441, 475},    {Forward, 1525, 375},
      {Stop, 1837, 316},    {Play, 1685, 427},    {Forward, 80, 624},  {Forward, 1721, 618}, {Play, 1647, 762},
      {Pause, 62, 843},     {Stop, 257, 951},     {Previous, 1100, 910}};
  constexpr float size = 85.f, faint = 0.13f;
  if (o <= 0.f) return;
  for (const Accent &a : kAccents)
    push({Op::Icon, Font::Regular, uint8_t(a.icon), false, a.x * W() / 1920.f, a.y, size * kIcons[a.icon].w / kIconH, size, 0, 0,
          faint * o, {}});
}

uint32_t row(float x, float y, float w, float h, bool focused, bool enabled, float anim) {
  if (focused) {
    // STATE_FOCUS 100% to 50% of the width, then fading (angle -85: horizontal here).
    // The game fades to 30% over a bright blurred scene; on our dark plates the
    // values at the end couldn't be read, so it stops at 55%.
    float a = anim;
    rect(x, y, w * 0.5f, h, withAlpha(col::Focus, a));
    gradient(x + w * 0.5f, y, w * 0.5f, h, withAlpha(col::Focus, a), withAlpha(col::Focus, 0.55f * a), false);
    outline(x, y, w, h, withAlpha(col::Focus, 0.30f * a), 1.5f);
    return enabled ? col::TextDark : withAlpha(col::TextDark, 0.5f);
  }
  return enabled ? col::TextHigh : col::TextLow;
}

void slider(float x, float y, float w, float v, bool focused) {
  v = v < 0 ? 0 : (v > 1 ? 1 : v);
  uint32_t track = focused ? withAlpha(col::TextDark, 0.35f) : withAlpha(col::Text, 0.30f);
  uint32_t on = focused ? col::TextDark : col::Accent; // the light pink is lost on the white row
  rect(x, y - 1.5f, w, 3.f, track);
  rect(x, y - 1.5f, w * v, 3.f, on);
  float k = focused ? 7.f : 5.f;
  rect(x + w * v - k, y - k, k * 2, k * 2, on, k);
}

void toggle(float right, float y, bool on) {
  const float x = right - kSwitchW, knob = 15.75f, in = 4.5f;
  rect(x + 0.75f, y + 0.75f, kSwitchW - 1.5f, kSwitchH - 1.5f, on ? col::Accent : 0x313131FFu, (kSwitchH - 1.5f) * 0.5f);
  rect(on ? right - in - knob : x + in, y + (kSwitchH - knob) * 0.5f, knob, knob, col::Text, knob * 0.5f);
}

void stepArrow(float x, float y, float size, bool forward, uint32_t c) {
  rect(x, y, size, size, withAlpha(c, 0.12f), 4.f);
  const float cx = x + size * 0.5f, cy = y + size * 0.5f, a = size * 0.2f, d = forward ? 1.f : -1.f;
  line(cx - a * 0.5f * d, cy - a, cx + a * 0.5f * d, cy, c, 2.f);
  line(cx + a * 0.5f * d, cy, cx - a * 0.5f * d, cy + a, c, 2.f);
}

void themeDivider(float x, float y, float w) {
  gradient(x, y, w, 2.f, col::Accent, withAlpha(col::Accent, 0.f), false);
}

void plate(float x, float y, float w, float h, float o) { rect(x, y, w, h, withAlpha(col::InkX, 0.62f * o)); }

// A CSS cubic-bezier: y at the point of the curve whose x is k.
static float bezier(float x1, float y1, float x2, float y2, float k) {
  if (k <= 0.f) return 0.f;
  if (k >= 1.f) return 1.f;
  auto at = [](float a, float b, float t) { return ((1 - t) * (1 - t) * 3 * a + (1 - t) * 3 * t * b + t * t) * t; };
  float lo = 0.f, hi = 1.f;
  for (int i = 0; i < 16; ++i) {
    float m = (lo + hi) * 0.5f;
    (at(x1, x2, m) < k ? lo : hi) = m;
  }
  return at(y1, y2, (lo + hi) * 0.5f);
}
float easeSnap(float k) { return bezier(.28f, 0.f, 0.f, 1.f, k); }
float easePop(float k) { return bezier(0.f, .82f, .20f, 1.f, k); }

void divider(float x, float y, float w) {
  rect(x, y, w * 0.54f, 1.f, withAlpha(col::Text, 0.20f));
  gradient(x + w * 0.54f, y, w * 0.46f, 1.f, withAlpha(col::Text, 0.20f), withAlpha(col::Text, 0.f), false);
}

void tabStrip(float x, float y, const char *const *labels, int count, int active, float px, float maxW,
              float *edges) {
  constexpr float grown = 1.25f; // the chosen tab's words
  static int s_active = -1;
  static float s_since = -1.f;
  if (active != s_active) {
    s_active = active;
    s_since = time();
  }
  const float pop = easePop((time() - s_since) / 0.2f);
  float gap = 28.f;
  if (maxW > 0 && count > 0) {
    float words = 0;
    for (int i = 0; i < count; ++i) words += measure(labels[i], Font::Condensed, px) * (i == active ? grown : 1.f);
    float spare = maxW - words;
    if (spare < gap * float(count - 1)) gap = std::max(14.f, spare / float(std::max(1, count - 1)));
    float total = words + gap * float(count - 1);
    if (total > maxW) {
      float k = (maxW - gap * float(count - 1)) / words;
      px *= std::max(0.6f, k);
    }
  }
  float cx = x;
  for (int i = 0; i < count; ++i) {
    bool on = i == active;
    const float size = on ? px * (1.f + (grown - 1.f) * pop) : px;
    float w = measure(labels[i], Font::Condensed, on ? px * grown : px);
    text(labels[i], cx, y - (size - px) * 1.02f, Font::Condensed, size, on ? col::Accent : col::TextHigh); // one baseline
    if (on) rect(cx, y + px * 1.35f, w, 2.f, withAlpha(col::Accent, pop));
    if (edges) { edges[i * 2] = cx; edges[i * 2 + 1] = cx + w; }
    cx += w + gap;
  }
}

float glyph(float x, float y, const std::string &label, float px, uint32_t c) {
  float tw = measure(label, Font::Condensed, px);
  float w = std::max(tw + 12.f, px * 1.4f), h = px * 1.4f;
  const bool disc = input::padInUse() && label.size() == 1 && strchr("ABXY", label[0]);
  rect(x, y, w, h, c, disc ? h * 0.5f : 5.f);
  text(label, x + w * 0.5f, y + (h - px * 1.25f) * 0.5f, Font::Condensed, px, withAlpha(col::InkX, float(c & 0xFF) / 255.f), Center);
  return w;
}

bool drawsInWindow() { return g_useWindow.load(); }

float hint(float right, float y, const std::string &label, const std::string &g, bool enabled) {
  // Caps label in condensed heavy (BUTTON_PROMPT_TEXT), then the glyph to its right (image 2: "SAVE PHOTO (X)").
  const float px = 20.f;
  uint32_t c = enabled ? col::Text : withAlpha(col::Text, 0.4f);
  const std::string up = lang::upper(label);
  float gw = measure(g, Font::Condensed, 18.f);
  gw = std::max(gw + 12.f, 18.f * 1.4f);
  float tw = measure(up, Font::Heavy, px);
  float x = right - gw;
  glyph(x, y, g, 18.f, c);
  text(up, x - 10.f, y + 1.f, Font::Heavy, px, c, Right);
  return gw + 10.f + tw;
}

} // namespace ve::vui
