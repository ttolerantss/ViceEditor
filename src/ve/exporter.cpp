// ViceEditor - exporting to a video file (see exporter.h).
#include "exporter.h"
#include "radiofile.h"
#include "actions.h"
#include "capture.h"
#include "camdrive.h"
#include "film.h"
#include "input.h"
#include "nat.h"
#include "paths.h"
#include "pace.h"
#include "replay.h"
#include "session.h"
#include "sound.h"
#include "spool.h"
#include "vui.h"

#include <windows.h>
#ifdef _WIN32
#include <commdlg.h>
#include <wincodec.h>
#else
#include "linux/platform.h"
#include "stb_image_write.h"
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <vector>

#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")

namespace ve::exporter {
namespace {

std::wstring widen(const std::string &s);

#ifdef _WIN32
constexpr char kNoGrab[] = "The frame grab couldn't hook DX12 (see vise.log).";
constexpr char kNoFrames[] = "The frame grab saw no frames. Frame generation may route around it: turn it off to export.";
constexpr char kNoFfmpeg[] = "ffmpeg.exe not found: put it in the ViceEditor folder or set FfmpegPath.";
#else
constexpr char kNoGrab[] = "The game's window can't be read: it has to run on X11 or XWayland.";
constexpr char kNoFrames[] = "The X server reported no new frames of the game's window.";
constexpr char kNoFfmpeg[] = "ffmpeg not found: install it, or set FfmpegPath.";
#endif

const char *kNames[] = {"MP4 (H.264)", "MP4 (H.265)", "MOV (ProRes 422 HQ)", "WebM (VP9)", "GIF", "PNG Sequence"};
const char *kExts[] = {"mp4", "mp4", "mov", "webm", "gif", "png"};

#ifndef _WIN32
#include "linux/exporter_linux.inc"
#else
std::string ffmpegPath() {
  std::string p = paths::iniString("FfmpegPath", "");
  if (!p.empty() && paths::exists(p)) return p;
  p = paths::root() + "\\ffmpeg.exe";
  if (paths::exists(p)) return p;
  char found[MAX_PATH];
  if (SearchPathA(nullptr, "ffmpeg.exe", nullptr, MAX_PATH, found, nullptr)) return found;
  return "";
}

// ---- ffmpeg pipe -------------------------------------------------------------
struct Encoder {
  HANDLE proc = nullptr, in = nullptr;
  bool open(const std::string &exe, const std::string &args) {
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 1 << 22)) return false;
    SetHandleInformation(wr, HANDLE_FLAG_INHERIT, 0);
    std::string log = paths::sub("Temp") + "\\ffmpeg.log";
    HANDLE logf = CreateFileA(log.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, 0, nullptr);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = rd;
    si.hStdOutput = logf;
    si.hStdError = logf;
    PROCESS_INFORMATION pi{};
    std::wstring cmd = widen("\"" + exe + "\" " + args);
    BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS,
                             nullptr, nullptr, &si, &pi);
    CloseHandle(rd);
    if (logf != INVALID_HANDLE_VALUE) CloseHandle(logf);
    if (!ok) {
      CloseHandle(wr);
      return false;
    }
    CloseHandle(pi.hThread);
    proc = pi.hProcess;
    in = wr;
    return true;
  }
  bool write(const uint8_t *p, size_t n) {
    while (n) {
      DWORD put = 0;
      if (!WriteFile(in, p, DWORD(n > (1u << 24) ? (1u << 24) : n), &put, nullptr) || !put) return false;
      p += put;
      n -= put;
    }
    return true;
  }
  bool finish(bool wait) {
    if (in) CloseHandle(in);
    in = nullptr;
    DWORD code = 1;
    if (proc) {
      if (wait) WaitForSingleObject(proc, 10 * 60 * 1000);
      else TerminateProcess(proc, 1);
      GetExitCodeProcess(proc, &code);
      CloseHandle(proc);
    }
    proc = nullptr;
    return code == 0;
  }
};

#endif // _WIN32

// audio: a .wav to put under the picture, or empty.
std::string ffmpegArgs(const Options &o, uint32_t w, uint32_t h, const std::string &out, const std::string &audio) {
  char in[160];
  snprintf(in, sizeof(in), "-y -hide_banner -f rawvideo -pix_fmt rgba -s %ux%u -r %d -i - ", w, h, o.fps);
  std::string a = in;
  const bool sound = !audio.empty() && o.format != Format::Gif;
  if (sound) a += "-i \"" + audio + "\" -map 0:v:0 -map 1:a:0 ";
  std::string vf;
  if (o.upscale > 1.01f) {
    char s[96];
    int ow = int(w * o.upscale) & ~1, oh = int(h * o.upscale) & ~1;
    snprintf(s, sizeof(s), "scale=%d:%d:flags=lanczos+accurate_rnd+full_chroma_int", ow, oh);
    vf = s;
  }
  const char *crf[] = {"23", "18", "12"};
  switch (o.format) {
  case Format::Mp4H264:
    a += std::string("-c:v libx264 -preset slow -crf ") + crf[o.quality] + " -pix_fmt yuv420p -movflags +faststart ";
    break;
  case Format::Mp4H265:
    a += std::string("-c:v libx265 -preset slow -crf ") + crf[o.quality] + " -pix_fmt yuv420p -tag:v hvc1 -movflags +faststart ";
    break;
  case Format::MovProRes:
    a += "-c:v prores_ks -profile:v 3 -pix_fmt yuv422p10le ";
    break;
  case Format::WebM:
    a += std::string("-c:v libvpx-vp9 -b:v 0 -crf ") + (o.quality == 2 ? "15" : o.quality == 1 ? "24" : "32") +
         " -row-mt 1 -pix_fmt yuv420p ";
    break;
  case Format::Gif: {
    // Two-pass palette in one graph; GIFs stay at most 720 px wide.
    std::string pre = vf.empty() ? "scale='min(720,iw)':-2:flags=lanczos" : vf + ",scale='min(720,iw)':-2:flags=lanczos";
    a += "-filter_complex \"[0:v]" + pre + ",split[a][b];[a]palettegen=stats_mode=diff[p];[b][p]paletteuse=dither=sierra2_4a\" ";
    vf.clear();
    break;
  }
  default:
    break;
  }
  if (!vf.empty()) a += "-vf " + vf + " ";
  if (sound)
    a += o.format == Format::MovProRes ? "-c:a pcm_s16le " : o.format == Format::WebM ? "-c:a libopus -b:a 192k " : "-c:a aac -b:a 256k ";
  a += "\"" + out + "\"";
  return a;
}

#ifdef _WIN32
// ---- PNG via WIC (no ffmpeg) ------------------------------------------------
bool writePng(const std::string &path, const uint8_t *rgba, uint32_t w, uint32_t h) {
  HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  IWICImagingFactory *f = nullptr;
  IWICStream *st = nullptr;
  IWICBitmapEncoder *enc = nullptr;
  IWICBitmapFrameEncode *fr = nullptr;
  bool ok = false;
  std::vector<uint8_t> bgra(size_t(w) * h * 4);
  for (size_t i = 0; i < size_t(w) * h; ++i) {
    bgra[i * 4 + 0] = rgba[i * 4 + 2];
    bgra[i * 4 + 1] = rgba[i * 4 + 1];
    bgra[i * 4 + 2] = rgba[i * 4 + 0];
    bgra[i * 4 + 3] = 255;
  }
  std::wstring wp = widen(path);
  do {
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f)))) break;
    if (FAILED(f->CreateStream(&st)) || FAILED(st->InitializeFromFilename(wp.c_str(), GENERIC_WRITE))) break;
    if (FAILED(f->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) || FAILED(enc->Initialize(st, WICBitmapEncoderNoCache))) break;
    if (FAILED(enc->CreateNewFrame(&fr, nullptr)) || FAILED(fr->Initialize(nullptr))) break;
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(fr->SetSize(w, h)) || FAILED(fr->SetPixelFormat(&fmt))) break;
    if (FAILED(fr->WritePixels(h, w * 4, UINT(bgra.size()), bgra.data()))) break;
    ok = SUCCEEDED(fr->Commit()) && SUCCEEDED(enc->Commit());
  } while (false);
  if (fr) fr->Release();
  if (enc) enc->Release();
  if (st) st->Release();
  if (f) f->Release();
  if (SUCCEEDED(co)) CoUninitialize();
  return ok;
}

// ---- Save dialog on its own thread (the game window keeps pumping) ----------
struct DialogJob {
  std::wstring filter, ext, initial, dir;
  wchar_t file[MAX_PATH] = {};
  std::atomic<int> state{0}; // 0 running, 1 ok, 2 cancelled
};
DWORD WINAPI dialogThread(void *p) {
  auto *j = static_cast<DialogJob *>(p);
  wcsncpy_s(j->file, j->initial.c_str(), _TRUNCATE);
  OPENFILENAMEW of{};
  of.lStructSize = sizeof(of);
  of.hwndOwner = GetForegroundWindow();
  of.lpstrFilter = j->filter.c_str();
  of.lpstrFile = j->file;
  of.nMaxFile = MAX_PATH;
  of.lpstrDefExt = j->ext.c_str();
  of.lpstrInitialDir = j->dir.empty() ? nullptr : j->dir.c_str();
  of.lpstrTitle = L"ViceEditor - Export";
  of.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
  j->state = GetSaveFileNameW(&of) ? 1 : 2;
  return 0;
}

#endif // _WIN32

std::wstring widen(const std::string &s) {
  int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
  std::wstring w(size_t(n > 0 ? n - 1 : 0), L'\0');
  if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
  return w;
}
#ifdef _WIN32
std::string narrow(const std::wstring &w) {
  int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
  std::string s(size_t(n > 0 ? n - 1 : 0), '\0');
  if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, s.data(), n, nullptr, nullptr);
  return s;
}

#endif

bool cancelPressed() { return input::keyPressed(VK_ESCAPE) || input::padPressed(0x2000 /* B */); }

} // namespace

const char *formatName(Format f) { return kNames[int(f) < int(Format::Count) ? int(f) : 0]; }
const char *formatExt(Format f) { return kExts[int(f) < int(Format::Count) ? int(f) : 0]; }
bool needsFfmpeg(Format f) { return f != Format::PngSequence; }
bool ffmpegFound() { return !ffmpegPath().empty(); }

bool chooseDestination(const Project &p, const Options &o, std::string &path) {
#ifndef _WIN32
  path = freeName(paths::safeFileName(p.name), o.format == Format::PngSequence, formatExt(o.format));
  return !path.empty();
#else
  DialogJob job;
  std::wstring ext = widen(formatExt(o.format));
  std::wstring name = widen(formatName(o.format));
  job.filter = name + L" (*." + ext + L")" + std::wstring(1, L'\0') + L"*." + ext + std::wstring(1, L'\0');
  job.ext = ext;
  job.initial = widen(paths::safeFileName(p.name)) + (o.format == Format::PngSequence ? L"_0000" : L"") + L"." + ext;
  job.dir = widen(paths::iniString("LastExportFolder", ""));
  HANDLE t = CreateThread(nullptr, 0, dialogThread, &job, 0, nullptr);
  if (!t) return false;
  while (job.state.load() == 0) scriptWait(0); // the game keeps running behind the dialog
  WaitForSingleObject(t, INFINITE);
  CloseHandle(t);
  if (job.state.load() != 1) return false;
  path = narrow(job.file);
  size_t slash = path.find_last_of("\\/");
  if (slash != std::string::npos) paths::iniSet("LastExportFolder", path.substr(0, slash));
  return true;
#endif
}

static bool runInner(Project &p, const Options &o, const std::string &path, void (*progress)(int, int, const char *),
                     std::string *error);

bool run(Project &p, const Options &o, const std::string &path, void (*progress)(int, int, const char *),
         std::string *error) {
  camdrive::suspend(true); // exact camera poses per frame, as Simple Camera's renderer does
  bool ok = runInner(p, o, path, progress, error);
  camdrive::suspend(false);
  game::log("export: %s", ok ? "finished" : error && !error->empty() ? error->c_str() : "failed");
  return ok;
}

static bool runInner(Project &p, const Options &o, const std::string &path, void (*progress)(int, int, const char *),
                     std::string *error) {
  auto failWith = [&](const char *why) {
    if (error) *error = why;
    return false;
  };
  // Hooking and the first grab take a second or two: say so instead of an empty screen.
  auto notice = [&](int n, int of, const char *status) {
    if (!progress) return;
    for (int i = 0; i < 2; ++i) {
      vui::beginFrame();
      progress(n, of, status);
      vui::endFrame();
      scriptWait(0);
    }
  };
  notice(0, 0, "Preparing");
  // Hooked only now: the frame grab patches the DX12 Present/ExecuteCommandLists
  // that VISE leaves alone for frame generation. Wait for a frame to pass through.
  if (!capture::install()) return failWith(kNoGrab);
  for (int i = 0; i < 120 && !capture::ready(); ++i) scriptWait(0);
  if (!capture::ready()) return failWith(kNoFrames);
  std::string ffmpeg;
  if (needsFfmpeg(o.format)) {
    ffmpeg = ffmpegPath();
    if (ffmpeg.empty()) return failWith(kNoFfmpeg);
  }
  // The clips to render.
  std::vector<int> clips;
  if (o.wholeProject)
    for (int i = 0; i < int(p.clips.size()); ++i) clips.push_back(i);
  else
    clips.push_back(o.clip);
  const int staged = session::isOpen() ? session::index() : -1;
  if (staged < 0)
    for (int i : clips)
      if (session::open(p, i, nullptr)) break;
  // How each clip lies on film. Its frames, and the frames it shares with the
  // next one in a crossfade; those are rendered twice and written once.
  struct Cut {
    int clip = 0, frames = 0, cross = 0;
    std::shared_ptr<const film::Warp> warp;
    float in = 0, out = 0; // fades
  };
  std::vector<Cut> cuts;
  int total = 0; // to render, for the progress bar
  for (int i : clips) {
    if (!session::clipAt(i)) continue;
    const ProjectClip &pc = p.clips[size_t(i)];
    Cut c;
    c.clip = i;
    c.warp = std::make_shared<film::Warp>(pc, session::startOf(i), session::endOf(i));
    c.frames = int(c.warp->length() * double(o.fps) + 1e-3);
    c.in = pc.fadeIn;
    c.out = pc.fadeOut;
    if (c.frames < 1) continue;
    total += c.frames;
    cuts.push_back(std::move(c));
  }
  for (size_t i = 0; i + 1 < cuts.size(); ++i) {
    const float want = p.clips[size_t(cuts[i].clip)].cross;
    cuts[i].cross = std::min({int(want * float(o.fps) + 0.5f), cuts[i].frames / 2, cuts[i + 1].frames / 2});
    if (cuts[i].cross > 0) cuts[i].out = cuts[i + 1].in = 0.f; // a crossfade instead of the fades there
  }
  if (total < 1) {
    if (staged < 0) session::close();
    return failWith("Nothing to export: the clips are empty.");
  }

  Encoder enc;
  bool encoderOpen = false;
  std::vector<float> accum;
  std::vector<uint8_t> frame;
  uint32_t W = 0, H = 0;
  int done = 0, written = 0; // frames rendered, frames in the file
  bool cancelled = false, failed = false;
  const int sub = o.subframes < 1 ? 1 : o.subframes;
  const int settle = paths::iniInt("ExportSettleFrames", 2); // frames for streaming/TAA to catch up
  std::string base = path;
  if (o.format == Format::PngSequence) {
    size_t dot = base.find_last_of('.');
    if (dot != std::string::npos) base.resize(dot);
    if (base.size() > 5 && base.compare(base.size() - 5, 5, "_0000") == 0) base.resize(base.size() - 5);
  }

  // With VISE's in-game overlay (UiBackend=1) the progress screen is left out
  // of frames being grabbed. Our own window is never in them, so there it stays
  // up; leaving it out made it blink.
  bool grabbing = false;
  // The clips' sound, cut and timed as the frames are.
  auto mixTo = [&](const std::string &wav) {
    std::vector<sound::Segment> parts;
    for (size_t i = 0; i < cuts.size(); ++i) {
      const ProjectClip &pc = p.clips[size_t(cuts[i].clip)];
      const float before = i ? float(cuts[i - 1].cross) / float(o.fps) : 0.f, after = float(cuts[i].cross) / float(o.fps);
      sound::Segment s;
      s.clipPath = pc.path;
      s.warp = cuts[i].warp;
      s.volume = pc.volume;
      if (pc.radio != 0) s.radio = radio::soundFor(pc.path, pc.radio); // skipped where there is none
      s.radioVolume = pc.radioVolume;
      s.seconds = double(cuts[i].frames) / double(o.fps);
      s.overlap = before;
      s.fadeIn = before > 0.f ? before : cuts[i].in;
      s.fadeOut = after > 0.f ? after : cuts[i].out;
      parts.push_back(s);
    }
    return sound::mix(parts, wav);
  };
  std::string audio; // the mixed .wav while ffmpeg reads it
  pace::Pace pace;
  bool still = false; // before the first frame: everyone stands, clothes come to rest
  double lastTick = game::now();
  auto step = [&](const char *status) {
    game::beginTick();
    const double nowAt = game::now(); // tickWallDt stops at 0.1 s
    const float t = pace.tick(game::tickDt(), fminf(0.5f, float(nowAt - lastTick)));
    lastTick = nowAt;
    input::beginFrame();
    vui::beginFrame();
    actions::blockThisFrame();
    nat::hideHudThisFrame(paths::iniInt("PhotoModeFlag", 1) == 1); // as the editor does each frame
    session::show(t, !still, false);
    nat::timeScale(still ? 0.5f : pace.scale()); // for the next game frame
    if (progress && (!grabbing || vui::drawsInWindow())) progress(done, total, status);
    vui::endFrame();
    if (cancelPressed()) cancelled = true;
    camdrive::endTick();
    scriptWait(0);
  };

  // One finished frame into the file.
  auto emit = [&](const std::vector<uint8_t> &rgba) {
    if (o.format == Format::PngSequence) {
      char name[32];
      snprintf(name, sizeof(name), "_%06d.png", written);
      if (!writePng(base + name, rgba.data(), W, H)) {
        if (error) *error = "Couldn't write the PNG (folder full or read-only?).";
        failed = true;
      }
    } else {
      if (!encoderOpen) {
        if (o.format != Format::Gif) {
          audio = paths::sub("Temp") + "\\export.wav";
          if (!mixTo(audio)) audio.clear();
        }
        if (!enc.open(ffmpeg, ffmpegArgs(o, W, H, path, audio))) {
          if (error) *error = "ffmpeg didn't start.";
          failed = true;
          return;
        }
        encoderOpen = true;
      }
      if (!enc.write(rgba.data(), rgba.size())) {
        if (error) *error = "ffmpeg stopped (see ViceEditor\\Temp\\ffmpeg.log).";
        failed = true;
      }
    }
    ++written;
  };
  Spool spool(paths::sub("Temp") + "\\crossfade.raw"); // the end of the last clip, waiting for this one
  auto spoolFailed = [&] {
    if (error) *error = "Couldn't keep the frames for a crossfade (is the disk full?).";
    failed = true;
  };
  // What waits, as it is: the clip it was to fade into can't be shown.
  auto flushSpool = [&] {
    while (spool.left() && !failed && !cancelled) {
      std::vector<uint8_t> f;
      if (!spool.blend(f, 1.f)) spoolFailed();
      else emit(f);
    }
  };

  // Nothing the user presses moves the camera while frames are rendered.
  session::setHold(true);
  std::string lastPath; // the clip before, and where it ended: a split runs on
  float lastEnd = -1.f;
  for (const Cut &cut : cuts) {
    if (cancelled || failed) break;
    const int ci = cut.clip;
    if (!session::open(p, ci, nullptr)) {
      flushSpool();
      lastPath.clear();
      continue;
    }
    const ProjectClip &pc = *session::pclip();
    // Another clip than the one on screen, with no keyframes: it starts behind
    // its player, as in the editor, not where the last clip's camera ended.
    if (pc.keys.empty() && pc.hasView) { // as it was left in the editor
      const bool game = pc.viewGame && session::hasGameCamera();
      session::setGameCamera(game);
      if (game) session::setLive(CamMode::Free, pc.view.target);
      else session::setLiveKey(pc.view, session::start());
    } else if (ci != staged && pc.keys.empty()) {
      if (!pc.hasView) session::setLive(CamMode::Free, -1);
      camtrack::Pose dp;
      dp.s = pc.look;
      if (!session::gameCamera() && session::defaultCamera(session::start(), dp)) session::setCamera(dp);
    }
    const float t0 = session::start();
    const int frames = cut.frames, shared = spool.left(); // shared: the first ones, with the last clip
    const bool runsOn = pc.path == lastPath && fabsf(t0 - lastEnd) < 0.002f && !shared;
    lastPath = pc.path;
    lastEnd = session::end();
    // The jump to the clip's start must be over before the first frame is
    // grabbed: it came out smeared from wherever the car and camera were, and
    // clothes and hair were still swinging from it.
    // The second half of a split has nothing to settle from: it runs on.
    if (!runsOn) {
      pace.start(t0);
      still = true;
      nat::timeScale(0.5f);
      for (int k = 0; k < 24 && !cancelled; ++k) step("Rendering");
      still = false;
    }
    nat::timeScale(pace::kCrawl);
    pace.game = pace.clip = 0;
    for (int f = 0; f < frames && !cancelled && !failed; ++f) {
      for (int s = 0; s < sub && !cancelled && !failed; ++s) {
        // The shutter is open for half of each frame, as a film camera's is.
        // Spread over all of it, few samples showed as separate ghosts.
        const float t = float(cut.warp->clipAt((double(f) + 0.5 * double(s) / double(sub)) / double(o.fps)));
        pace.to(t);
        // A gun's flash is gone after a frame: fired while the picture still
        // settled, it was over before the grab.
        replay::holdShots(true);
        while (!pace.arrived() && !cancelled) step("Rendering");
        for (int k = 1; k < settle && !cancelled; ++k) step("Rendering");
        replay::holdShots(false);
        grabbing = true;
        step("Rendering"); // one frame with no progress screen before the grab
        capture::request();
        const double asked = game::now(); // time enough for a few stalled copies
        while (!capture::done() && !cancelled && game::now() - asked < 15.0) step("Rendering");
        grabbing = false;
        if (!capture::ok()) {
          const bool none = !capture::done();
          if (none) capture::cancel();
          if (error) *error = std::string("Frame grab failed: ") + (none ? "no picture came in 15 s" : capture::lastError());
          failed = true;
          break;
        }
        const auto &px = capture::pixels();
        if (!W) {
          W = capture::width() & ~1u;
          H = capture::height() & ~1u;
        }
        if (capture::width() < W || capture::height() < H) {
          if (error) *error = "The game window changed size during the export.";
          failed = true;
          break;
        }
        if (accum.size() != size_t(W) * H * 4) accum.assign(size_t(W) * H * 4, 0.f);
        if (s == 0) std::fill(accum.begin(), accum.end(), 0.f);
        uint32_t stride = capture::width() * 4;
        for (uint32_t y = 0; y < H; ++y) {
          const uint8_t *row = px.data() + size_t(y) * stride;
          float *acc = &accum[size_t(y) * W * 4];
          for (uint32_t x = 0; x < W * 4; ++x) acc[x] += row[x];
        }
      }
      if (cancelled || failed) break;
      frame.resize(size_t(W) * H * 4);
      const float gain = film::fadeGain((double(f) + 0.5) / double(o.fps), double(frames) / double(o.fps), cut.in, cut.out);
      const float inv = gain / float(sub);
      for (size_t i = 0; i < frame.size(); ++i) frame[i] = uint8_t(fminf(255.f, accum[i] * inv + 0.5f));

      if (f >= frames - cut.cross) { // held back for the next clip to come in over
        if (!spool.put(frame)) spoolFailed();
      } else {
        if (f < shared && !spool.blend(frame, 1.f - (float(f) + 0.5f) / float(shared))) spoolFailed();
        if (!failed) emit(frame);
      }
      ++done;
    }
    game::log("export: clip %d, %.2f s of game time for %.2f s of clip (a game frame took %.0f ms)", ci, pace.game, pace.clip, pace.wall * 1000.f);
  }
  flushSpool();
  session::setHold(false);
  replay::holdShots(false);
  if (staged < 0) session::close(); // else the editor still has it open: closing cost a full reload
  if (encoderOpen) {
    notice(done, total, "Encoding");
    bool ok = enc.finish(!cancelled && !failed);
    if (!ok && !cancelled && !failed) {
      if (error) *error = "ffmpeg reported an error (see ViceEditor\\Temp\\ffmpeg.log).";
      failed = true;
    }
  }
  if (!audio.empty()) DeleteFileA(audio.c_str());
  if (o.format == Format::PngSequence && !cancelled && !failed) mixTo(base + ".wav"); // beside the pictures
  if (cancelled) {
    if (o.format != Format::PngSequence) DeleteFileW(widen(path).c_str());
    if (error) *error = "Export cancelled.";
    return false;
  }
  return !failed;
}

} // namespace ve::exporter
