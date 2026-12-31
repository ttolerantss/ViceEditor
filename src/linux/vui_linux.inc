// ViceEditor on Linux - drawing the UI kit's list (included by ve/vui.cpp, in its
// unnamed namespace). No Direct2D here: shapes and text are drawn in memory and
// shown in a window over the game's (overlay.cpp). Faces come from the game, as on
// Windows, or from the system's own through fontconfig.

// ---- Faces ------------------------------------------------------------------------
std::mutex g_fontLock; // everything about fonts
struct Face {
  std::vector<uint8_t> file;
  stbtt_fontinfo info{};
  bool ok = false;
  float up = 0, line = 0; // ascent and line height for 1 px of em
  bool open(std::vector<uint8_t> bytes, int index = 0) {
    file = std::move(bytes);
    const int at = file.size() > 12 ? stbtt_GetFontOffsetForIndex(file.data(), index) : -1;
    ok = at >= 0 && stbtt_InitFont(&info, file.data(), at);
    if (!ok) return false;
    int a = 0, d = 0, g = 0;
    stbtt_GetFontVMetrics(&info, &a, &d, &g);
    const float k = stbtt_ScaleForMappingEmToPixels(&info, 1.f);
    up = float(a) * k;
    line = float(a - d + g) * k;
    return true;
  }
};
Face g_face[int(Font::Count)];
bool g_game[int(Font::Count)] = {}; // the game's own, not the system's
bool g_fontsTried = false, g_anyFace = false;

std::vector<uint8_t> bytesOf(const std::string &path) {
  std::vector<uint8_t> b;
  FILE *f = lnx::openFile(path.c_str(), "rb");
  if (!f) return b;
  uint8_t part[65536];
  for (size_t n; (n = fread(part, 1, sizeof(part), f)) > 0;) b.insert(b.end(), part, part + n);
  fclose(f);
  return b;
}
bool systemFace(Face &f, const std::string &pattern) {
  std::string said;
  if (!lnx::run({"fc-match", "-f", "%{index}:%{file}", pattern}, &said)) return false;
  const size_t c = said.find(':');
  return c != std::string::npos && f.open(bytesOf(said.substr(c + 1)), atoi(said.c_str()) & 0xFFFF);
}

void loadFonts() {
  if (g_fontsTried) return;
  g_fontsTried = true;
  std::vector<gamefonts::Face> faces;
  std::string why;
  gamefonts::load(faces, why, nullptr);
  const std::string dir = paths::sub("Fonts");
  static const char *kSystem[int(Font::Count)] = {"sans", "sans:bold", "sans:bold:semicondensed", "sans:black:semicondensed", "monospace:bold", "sans:italic"};
  int game = 0;
  for (int i = 0; i < int(Font::Count); ++i) {
    const std::string want = std::string(kFile[i]).substr(0, strlen(kFile[i]) - 4);
    for (const gamefonts::Face &f : faces)
      if (f.name == want && g_face[i].open(f.ttf)) g_game[i] = true;
    if (!g_game[i]) g_game[i] = g_face[i].open(bytesOf(dir + "/" + kFile[i]));
    if (g_game[i]) ++game, g_anyFace = true;
    else if (!systemFace(g_face[i], kSystem[i])) hostLog("ui: no font for \"%s\" (is fontconfig's fc-match there?)", kSystem[i]);
  }
  hostLog("ui: %d of %d faces are the game's%s%s%s", game, int(Font::Count), why.empty() ? "" : " (", why.c_str(), why.empty() ? "" : ")");
}

// The face that has a character: its own, or the first of the system's that does.
Face &faceFor(int font, int c) {
  if (c < 0x80 || stbtt_FindGlyphIndex(&g_face[font].info, c)) return g_face[font];
  static std::unordered_map<int, Face *> s_by; // by blocks of 256
  static std::vector<std::unique_ptr<Face>> s_more;
  auto it = s_by.find(c >> 8);
  if (it != s_by.end()) return it->second ? *it->second : g_face[font];
  Face *got = nullptr;
  for (auto &f : s_more)
    if (stbtt_FindGlyphIndex(&f->info, c)) got = f.get();
  if (!got) {
    char pattern[48];
    snprintf(pattern, sizeof(pattern), "sans:charset=%x", unsigned(c));
    auto f = std::make_unique<Face>();
    if (systemFace(*f, pattern) && stbtt_FindGlyphIndex(&f->info, c)) {
      got = f.get();
      s_more.push_back(std::move(f));
    }
  }
  s_by[c >> 8] = got;
  return got ? *got : g_face[font];
}

// Calls put(face, glyph, x) for each character; returns the width.
template <class F> float setText(const std::wstring &s, Font font, float px, F put) {
  const int fi = int(font);
  if (!g_face[fi].ok) return float(s.size()) * px * 0.5f;
  const float space = g_game[fi] ? kTracking[fi] * px : 0.f;
  float x = 0;
  int before = 0;
  const Face *last = nullptr;
  for (wchar_t c : s) {
    Face &f = faceFor(fi, int(c));
    const float k = stbtt_ScaleForMappingEmToPixels(&f.info, px);
    const int g = stbtt_FindGlyphIndex(&f.info, int(c));
    if (last == &f && before) x += float(stbtt_GetGlyphKernAdvance(&f.info, before, g)) * k;
    int wide_ = 0;
    stbtt_GetGlyphHMetrics(&f.info, g, &wide_, nullptr);
    put(f, g, x + space * 0.5f);
    x += float(wide_) * k + space;
    before = g;
    last = &f;
  }
  return x;
}
float measureLocked(const std::wstring &s, Font f, float px) {
  return setText(s, f, px, [](Face &, int, float) {});
}

struct GlyphPicture {
  std::vector<uint8_t> a;
  int w = 0, h = 0, x = 0, y = 0;
};
const GlyphPicture &pictureOf(Face &f, int glyph, float px, int part) { // part: quarters of a pixel to the right
  struct Key {
    const Face *f; int g, px, part;
    bool operator==(const Key &o) const { return f == o.f && g == o.g && px == o.px && part == o.part; }
  };
  struct Hash {
    size_t operator()(const Key &k) const { return (reinterpret_cast<size_t>(k.f) >> 4) * 31 + size_t(k.g) * 1000003 + size_t(k.px) * 8191 + size_t(k.part); }
  };
  static std::unordered_map<Key, GlyphPicture, Hash> s_all;
  if (s_all.size() > 8000) s_all.clear();
  const Key key{&f, glyph, int(px * 8.f + 0.5f), part};
  auto it = s_all.find(key);
  if (it != s_all.end()) return it->second;
  GlyphPicture &p = s_all[key];
  const float k = stbtt_ScaleForMappingEmToPixels(&f.info, float(key.px) / 8.f), dx = float(part) * 0.25f;
  int x1 = 0, y1 = 0;
  stbtt_GetGlyphBitmapBoxSubpixel(&f.info, glyph, k, k, dx, 0, &p.x, &p.y, &x1, &y1);
  p.w = x1 - p.x;
  p.h = y1 - p.y;
  if (p.w <= 0 || p.h <= 0 || p.w > 2048 || p.h > 2048) p.w = p.h = 0;
  p.a.resize(size_t(p.w) * size_t(p.h));
  if (p.w) stbtt_MakeGlyphBitmapSubpixel(&f.info, p.a.data(), p.w, p.h, p.w, k, k, dx, 0, glyph);
  return p;
}

// ---- Pictures --------------------------------------------------------------------------------
struct Picture {
  uint32_t stamp = 0;
  int w = 0, h = 0;
  std::vector<uint8_t> rgba;
  uint64_t used = 0;
};
std::unordered_map<std::wstring, Picture> g_pictures;
uint64_t g_pictureUse = 0;

void loadSheet() {
  int w = 0, h = 0, n = 0;
  if (uint8_t *p = stbi_load_from_memory(veIconSheet, int(veIconSheetEnd - veIconSheet), &w, &h, &n, 4)) {
    g_sheet.assign(p, p + size_t(w) * size_t(h) * 4);
    g_sheetW = UINT(w);
    g_sheetH = UINT(h);
    stbi_image_free(p);
  } else hostLog("ui: the icon sheet couldn't be read");
}

const Picture *pictureFor(const std::wstring &file, uint32_t stamp, int &reads) {
  auto it = g_pictures.find(file);
  if (it == g_pictures.end() || it->second.stamp != stamp) {
    if (reads >= 2) return nullptr; // a list opening mustn't stop the drawing for ten files
    ++reads;
    if (it == g_pictures.end() && g_pictures.size() >= 24)
      g_pictures.erase(std::min_element(g_pictures.begin(), g_pictures.end(), [](const auto &a, const auto &b) { return a.second.used < b.second.used; }));
    Picture p;
    p.stamp = stamp;
    const std::vector<uint8_t> b = bytesOf(lnx::posix(file.c_str()));
    int n = 0;
    if (uint8_t *px = b.empty() ? nullptr : stbi_load_from_memory(b.data(), int(b.size()), &p.w, &p.h, &n, 4)) {
      p.rgba.assign(px, px + size_t(p.w) * size_t(p.h) * 4);
      stbi_image_free(px);
    }
    it = g_pictures.insert_or_assign(file, std::move(p)).first;
  }
  it->second.used = ++g_pictureUse;
  return &it->second;
}

// ---- Shapes ------------------------------------------------------------------------------------
struct Canvas {
  int w = 0, h = 0;
  std::vector<uint8_t> px; // premultiplied BGRA
  struct Box { int x0, y0, x1, y1; };
  std::vector<Box> clips;

  void size(int nw, int nh) {
    w = nw;
    h = nh;
    px.assign(size_t(w) * size_t(h) * 4, 0);
    clips.assign(1, {0, 0, w, h});
  }
  // c: 0xRRGGBBAA, k: 0..1 of it
  void put(int x, int y, uint32_t c, float k) {
    const uint32_t a = uint32_t(float(c & 255) * k + 0.5f);
    if (!a) return;
    uint8_t *p = &px[(size_t(y) * size_t(w) + size_t(x)) * 4];
    const uint32_t rest = 255 - a;
    p[0] = uint8_t(((c >> 8 & 255) * a + p[0] * rest + 127) / 255);
    p[1] = uint8_t(((c >> 16 & 255) * a + p[1] * rest + 127) / 255);
    p[2] = uint8_t(((c >> 24) * a + p[2] * rest + 127) / 255);
    p[3] = uint8_t((255 * a + p[3] * rest + 127) / 255);
  }
  // Each pixel the box touches: paint(x, y, how much of the pixel is in it)
  template <class F> void each(float x0, float y0, float x1, float y1, F paint) {
    const Box &b = clips.back();
    const int ax = std::max(b.x0, int(std::floor(x0))), ay = std::max(b.y0, int(std::floor(y0)));
    const int bx = std::min(b.x1, int(std::ceil(x1))), by = std::min(b.y1, int(std::ceil(y1)));
    for (int y = ay; y < by; ++y) {
      const float cy = std::min(y1, float(y + 1)) - std::max(y0, float(y));
      for (int x = ax; x < bx; ++x) paint(x, y, cy * (std::min(x1, float(x + 1)) - std::max(x0, float(x))));
    }
  }
  static float toRounded(float px_, float py, float x0, float y0, float x1, float y1, float r) { // distance to its edge, inside is negative
    r = std::min(r, std::min(x1 - x0, y1 - y0) * 0.5f);
    const float qx = std::fabs(px_ - (x0 + x1) * 0.5f) - (x1 - x0) * 0.5f + r, qy = std::fabs(py - (y0 + y1) * 0.5f) - (y1 - y0) * 0.5f + r;
    const float ox = std::max(qx, 0.f), oy = std::max(qy, 0.f);
    return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.f) - r;
  }
  // Square boxes end on whole pixels, so two side by side have no seam; hairlines stay as they are.
  static void whole(float &a, float &b) {
    if (b - a >= 3.f) a = std::floor(a + 0.5f), b = std::floor(b + 0.5f);
  }
  void rect(float x0, float y0, float x1, float y1, float r, uint32_t c) {
    if (r <= 0) whole(x0, x1), whole(y0, y1);
    if (r <= 0) return each(x0, y0, x1, y1, [&](int x, int y, float k) { put(x, y, c, k); });
    each(x0 - 1, y0 - 1, x1 + 1, y1 + 1, [&](int x, int y, float) {
      put(x, y, c, std::clamp(0.5f - toRounded(float(x) + 0.5f, float(y) + 0.5f, x0, y0, x1, y1, r), 0.f, 1.f));
    });
  }
  void outline(float x0, float y0, float x1, float y1, float r, float t, uint32_t c) {
    const float o = t * 0.5f;
    if (r <= 0) { // four sides that don't overlap
      rect(x0 - o, y0 - o, x1 + o, y0 + o, 0, c);
      rect(x0 - o, y1 - o, x1 + o, y1 + o, 0, c);
      rect(x0 - o, y0 + o, x0 + o, y1 - o, 0, c);
      rect(x1 - o, y0 + o, x1 + o, y1 - o, 0, c);
      return;
    }
    each(x0 - o - 1, y0 - o - 1, x1 + o + 1, y1 + o + 1, [&](int x, int y, float) {
      const float d = std::fabs(toRounded(float(x) + 0.5f, float(y) + 0.5f, x0, y0, x1, y1, r)) - o;
      put(x, y, c, std::clamp(0.5f - d, 0.f, 1.f));
    });
  }
  void line(float x0, float y0, float x1, float y1, float t, uint32_t c) {
    const float dx = x1 - x0, dy = y1 - y0, len = std::sqrt(dx * dx + dy * dy), o = t * 0.5f;
    if (len < 0.01f) return;
    const float ux = dx / len, uy = dy / len;
    each(std::min(x0, x1) - o - 1, std::min(y0, y1) - o - 1, std::max(x0, x1) + o + 1, std::max(y0, y1) + o + 1, [&](int x, int y, float) {
      const float qx = float(x) + 0.5f - x0, qy = float(y) + 0.5f - y0, along = qx * ux + qy * uy;
      const float k = std::clamp(o + 0.5f - std::fabs(qx * uy - qy * ux), 0.f, std::min(1.f, t));
      put(x, y, c, k * std::clamp(std::min(along, len - along) + 0.5f, 0.f, 1.f));
    });
  }
  void gradient(float x0, float y0, float x1, float y1, uint32_t c0, uint32_t c1, bool vertical) {
    whole(x0, x1), whole(y0, y1);
    each(x0, y0, x1, y1, [&](int x, int y, float k) {
      const float t = std::clamp(vertical ? (float(y) + 0.5f - y0) / (y1 - y0) : (float(x) + 0.5f - x0) / (x1 - x0), 0.f, 1.f);
      uint32_t c = 0;
      for (int s = 0; s < 32; s += 8) c |= uint32_t(float(c0 >> s & 255) * (1.f - t) + float(c1 >> s & 255) * t + 0.5f) << s;
      put(x, y, c, k);
    });
  }
  // Part of an RGBA picture (sx, sy, sw, sh), scaled into the box.
  void image(const uint8_t *src, int iw, int ih, float sx, float sy, float sw, float sh, float x0, float y0, float x1, float y1, float o) {
    each(x0, y0, x1, y1, [&](int x, int y, float k) {
      const float u = sx + (float(x) + 0.5f - x0) / (x1 - x0) * sw - 0.5f, v = sy + (float(y) + 0.5f - y0) / (y1 - y0) * sh - 0.5f;
      const int ix = int(std::floor(u)), iy = int(std::floor(v));
      const float fx = u - float(ix), fy = v - float(iy);
      float sum[4] = {};
      for (int j = 0; j < 2; ++j)
        for (int i = 0; i < 2; ++i) {
          const uint8_t *p = src + (size_t(std::clamp(iy + j, 0, ih - 1)) * size_t(iw) + size_t(std::clamp(ix + i, 0, iw - 1))) * 4;
          const float part = (i ? fx : 1.f - fx) * (j ? fy : 1.f - fy), a = part * float(p[3]);
          for (int c = 0; c < 3; ++c) sum[c] += float(p[c]) * a;
          sum[3] += a;
        }
      if (sum[3] < 0.5f) return;
      const uint32_t c = uint32_t(sum[0] / sum[3] + 0.5f) << 24 | uint32_t(sum[1] / sum[3] + 0.5f) << 16 | uint32_t(sum[2] / sum[3] + 0.5f) << 8 |
                         uint32_t(sum[3] + 0.5f);
      put(x, y, c, k * o);
    });
  }
  void text(const std::wstring &s, Font font, float px_, float x, float y, uint32_t c) {
    setText(s, font, px_, [&](Face &f, int glyph, float at) {
      const float gx = x + at;
      const int whole = int(std::floor(gx)), part = std::min(3, int((gx - float(whole)) * 4.f));
      const GlyphPicture &g = pictureOf(f, glyph, px_, part);
      const int left = whole + g.x, top = int(std::floor(y + g_face[int(font)].up * px_ + 0.5f)) + g.y;
      const Box &b = clips.back();
      for (int j = std::max(0, b.y0 - top); j < g.h && top + j < b.y1; ++j)
        for (int i = std::max(0, b.x0 - left); i < g.w && left + i < b.x1; ++i)
          if (const uint8_t a = g.a[size_t(j) * size_t(g.w) + size_t(i)]) put(left + i, top + j, c, float(a) / 255.f);
    });
  }
};

std::atomic<bool> g_useWindow{true};
void VISE_CALL onHud(void *, const vise_draw_api_v1 *) {}
HANDLE g_wake = nullptr;
std::atomic<bool> g_dirty{false};

void paintList(Canvas &cv, const std::vector<Prim> &list, float s) {
  int reads = 0;
  bool pictures = false;
  for (const Prim &p : list) {
    const float x0 = p.x * s, y0 = p.y * s, x1 = (p.x + p.w) * s, y1 = (p.y + p.h) * s;
    switch (p.op) {
    case Op::Rect: cv.rect(x0, y0, x1, y1, p.f * s, p.c0); break;
    case Op::Gradient: cv.gradient(x0, y0, x1, y1, p.c0, p.c1, p.vertical); break;
    case Op::Outline: cv.outline(x0, y0, x1, y1, p.f * s, float(p.c1) / 100.f * s, p.c0); break;
    case Op::Line: cv.line(x0, y0, p.w * s, p.h * s, p.f * s, p.c0); break;
    case Op::PushClip: {
      const Canvas::Box b = cv.clips.back();
      cv.clips.push_back({std::max(b.x0, int(x0 + 0.5f)), std::max(b.y0, int(y0 + 0.5f)), std::min(b.x1, int(x1 + 0.5f)), std::min(b.y1, int(y1 + 0.5f))});
      break;
    }
    case Op::PopClip:
      if (cv.clips.size() > 1) cv.clips.pop_back();
      break;
    case Op::Icon:
      if (!g_sheet.empty()) {
        const IconAt &i = kIcons[p.align];
        cv.image(g_sheet.data(), int(g_sheetW), int(g_sheetH), i.x, i.y, i.w, kIconH, x0, y0, x1, y1, p.f);
      }
      break;
    case Op::Image: {
      pictures = true;
      const Picture *pic = pictureFor(p.str, p.c1, reads);
      if (!pic) g_dirty = true; // the rest on the next repaint
      else if (pic->w > 0) cv.image(pic->rgba.data(), pic->w, pic->h, 0, 0, float(pic->w), float(pic->h), x0, y0, x1, y1, p.f);
      break;
    }
    case Op::Text: {
      std::lock_guard<std::mutex> lock(g_fontLock);
      const float px = p.h * s;
      float x = x0;
      if (p.align != Left) x -= measureLocked(p.str, p.font, px) * (p.align == Center ? 0.5f : 1.f);
      cv.text(p.str, p.font, px, std::floor(x), std::floor(y0), p.c0);
      break;
    }
    }
  }
  if (!pictures) g_pictures.clear();
}

DWORD WINAPI windowThread(void *) {
  lnx::Overlay over;
  if (!over.ok()) {
    hostLog("ui: no X server with see-through windows, the editor can't show");
    return 0;
  }
  Canvas cv;
  std::vector<Prim> list;
  lnx::GameWindow last;
  bool shown = false, told = false;
  const ULONGLONG start = GetTickCount64();
  for (;;) {
    WaitForSingleObject(g_wake, 100);
    const lnx::GameWindow at = lnx::gameWindow();
    if (!at.id) {
      if (!told && GetTickCount64() - start > 30000) {
        told = true;
        hostLog("ui: %s", lnx::sessionNote().c_str());
      }
    } else if (at.h > 0) g_aspect = float(at.w) / float(at.h);
    const bool dirty = g_dirty.exchange(false);
    if (dirty) {
      std::lock_guard<std::mutex> lock(g_listLock);
      list = g_ready;
    }
    if (list.empty() || !at.front || at.w <= 0 || at.h <= 0) {
      if (shown) over.hide();
      shown = false;
      continue;
    }
    if (!dirty && shown && at.x == last.x && at.y == last.y && at.w == last.w && at.h == last.h) continue;
    const ULONGLONG began = GetTickCount64();
    cv.size(at.w, at.h);
    paintList(cv, list, float(at.h) / 1080.f);
    over.show(at, cv.px.data(), at.w, at.h);
    shown = true;
    last = at;
    const ULONGLONG took = GetTickCount64() - began; // at most 40 a second: it is drawn by the processor
    if (took < 25) Sleep(DWORD(25 - took));
  }
}
