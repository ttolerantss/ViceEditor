// ViceEditor - pictures of clips and projects (see thumbs.h).
#include "thumbs.h"
#include "capture.h"
#include "game.h"
#include "paths.h"

#include <windows.h>
#ifdef _WIN32
#include <wincodec.h>
#else
#include "stb_image_write.h"
#endif

#include <algorithm>
#include <thread>
#include <unordered_map>

#pragma comment(lib, "windowscodecs.lib")

namespace ve::thumbs {
namespace {

std::string g_for; // what the requested frame is for; empty: nothing asked
double g_askedAt = 0;

struct Seen {
  uint32_t stamp = 0;
  double at = -10;
};
std::unordered_map<std::string, Seen> g_seen;

#ifdef _WIN32
template <class T> void release(T *&p) {
  if (p) p->Release();
  p = nullptr;
}
#endif

} // namespace

bool enabled() {
  static const bool on = paths::iniInt("Pictures", 1) == 1;
  return on;
}

std::vector<uint8_t> shrink(const uint8_t *rgba, uint32_t w, uint32_t h, uint32_t &outW, uint32_t &outH, bool whole) {
  outW = outH = 0;
  if (!rgba || w < 16 || h < 9) return {};
  uint32_t cw = w, ch = h; // the 16:9 middle
  if (whole) {} // all of it, whatever its shape
  else if (uint64_t(w) * 9 > uint64_t(h) * 16) cw = h * 16 / 9;
  else ch = w * 9 / 16;
  const uint32_t x0 = (w - cw) / 2, y0 = (h - ch) / 2;
  outH = std::min(540u, ch);
  outW = whole ? std::max(1u, uint32_t(uint64_t(cw) * outH / ch)) : std::min(960u, cw);
  std::vector<uint8_t> out(size_t(outW) * outH * 3);
  for (uint32_t y = 0; y < outH; ++y) {
    const uint32_t ya = y0 + uint32_t(uint64_t(y) * ch / outH), yb = std::max(ya + 1, y0 + uint32_t(uint64_t(y + 1) * ch / outH));
    for (uint32_t x = 0; x < outW; ++x) {
      const uint32_t xa = x0 + uint32_t(uint64_t(x) * cw / outW), xb = std::max(xa + 1, x0 + uint32_t(uint64_t(x + 1) * cw / outW));
      uint32_t r = 0, g = 0, b = 0;
      for (uint32_t sy = ya; sy < yb; ++sy)
        for (uint32_t sx = xa; sx < xb; ++sx) {
          const uint8_t *p = rgba + (size_t(sy) * w + sx) * 4;
          r += p[0];
          g += p[1];
          b += p[2];
        }
      const uint32_t n = (yb - ya) * (xb - xa);
      uint8_t *o = &out[(size_t(y) * outW + x) * 3];
      o[0] = uint8_t((b + n / 2) / n);
      o[1] = uint8_t((g + n / 2) / n);
      o[2] = uint8_t((r + n / 2) / n);
    }
  }
  return out;
}

bool writeJpeg(const std::string &file, const std::vector<uint8_t> &bgr, uint32_t w, uint32_t h) {
  if (bgr.size() < size_t(w) * h * 3 || !w) return false;
  // Written beside it first: the menus never read half a picture.
  const std::string part = file + ".part";
#ifdef _WIN32
  const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  wchar_t name[MAX_PATH * 2] = L"";
  MultiByteToWideChar(CP_ACP, 0, part.c_str(), -1, name, MAX_PATH * 2);
  IWICImagingFactory *f = nullptr;
  IWICStream *st = nullptr;
  IWICBitmapEncoder *enc = nullptr;
  IWICBitmapFrameEncode *fr = nullptr;
  WICPixelFormatGUID fmt = GUID_WICPixelFormat24bppBGR;
  bool ok = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f))) &&
            SUCCEEDED(f->CreateStream(&st)) && SUCCEEDED(st->InitializeFromFilename(name, GENERIC_WRITE)) &&
            SUCCEEDED(f->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &enc)) &&
            SUCCEEDED(enc->Initialize(st, WICBitmapEncoderNoCache)) && SUCCEEDED(enc->CreateNewFrame(&fr, nullptr)) &&
            SUCCEEDED(fr->Initialize(nullptr)) && SUCCEEDED(fr->SetSize(w, h)) && SUCCEEDED(fr->SetPixelFormat(&fmt)) &&
            IsEqualGUID(fmt, GUID_WICPixelFormat24bppBGR) &&
            SUCCEEDED(fr->WritePixels(h, w * 3, UINT(size_t(w) * h * 3), const_cast<BYTE *>(bgr.data()))) &&
            SUCCEEDED(fr->Commit()) && SUCCEEDED(enc->Commit());
  release(fr);
  release(enc);
  release(st);
  release(f);
  if (SUCCEEDED(co)) CoUninitialize();
#else
  std::vector<uint8_t> rgb(bgr.begin(), bgr.begin() + long(size_t(w) * h * 3));
  for (size_t i = 0; i + 2 < rgb.size(); i += 3) std::swap(rgb[i], rgb[i + 2]);
  FILE *f = fopen(part.c_str(), "wb");
  bool ok = f && stbi_write_jpg_to_func([](void *to, void *p, int n) { fwrite(p, 1, size_t(n), static_cast<FILE *>(to)); }, f, int(w), int(h), 3,
                                        rgb.data(), 90);
  if (f) ok = !ferror(f) && ok, ok = fclose(f) == 0 && ok;
#endif
  if (ok) ok = MoveFileExA(part.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
  if (!ok) DeleteFileA(part.c_str());
  return ok;
}

bool ask(const std::string &path) {
  if (!enabled() || path.empty() || busy() || !capture::install()) return false;
  g_for = path;
  g_askedAt = game::now();
  capture::request();
  return true;
}

bool busy() { return !g_for.empty(); }

void drop() {
  if (g_for.empty()) return;
  g_for.clear();
  capture::cancel();
}

void tick() {
  if (g_for.empty()) return;
  if (!capture::done()) {
    if (game::now() - g_askedAt > 3.0) {
      game::log("picture: no frame came for %s", g_for.c_str());
      drop();
    }
    return;
  }
  const std::string path = g_for;
  g_for.clear();
  if (!capture::ok()) {
    game::log("picture: %s", capture::lastError());
    return;
  }
  uint32_t w = 0, h = 0;
  std::vector<uint8_t> little = shrink(capture::pixels().data(), capture::width(), capture::height(), w, h);
  // Compressing and writing take a while: not on the game's thread.
  std::thread([file = fileFor(path), little = std::move(little), w, h] { writeJpeg(file, little, w, h); }).detach();
}

uint32_t stamp(const std::string &path) {
  if (path.empty()) return 0;
  Seen &s = g_seen[path];
  const double now = game::now();
  if (now - s.at < 0.5) return s.stamp; // the lists ask every frame
  s.at = now;
  s.stamp = 0;
  WIN32_FILE_ATTRIBUTE_DATA d{};
  if (GetFileAttributesExA(fileFor(path).c_str(), GetFileExInfoStandard, &d) && d.nFileSizeLow)
    s.stamp = (d.ftLastWriteTime.dwLowDateTime ^ d.ftLastWriteTime.dwHighDateTime) | 1u;
  return s.stamp;
}

} // namespace ve::thumbs
