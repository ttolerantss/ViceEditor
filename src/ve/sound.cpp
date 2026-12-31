// ViceEditor - the game's sound, recorded with each clip (see sound.h).
#include "sound.h"
#include "paths.h"

#include <windows.h>
#ifdef _WIN32
#include <audioclient.h>
#include <audiopolicy.h>
#include <audioclientactivationparams.h>
#include <mmdeviceapi.h>
#else
#include "linux/pulse.h"
#endif

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>

#pragma comment(lib, "mmdevapi.lib")
#pragma comment(lib, "ole32.lib")

namespace game {
void log(const char *fmt, ...);
}

namespace ve::sound {
namespace {

constexpr int kRate = 48000;
using Pcm = std::vector<int16_t>; // interleaved stereo

double clockNow() { // seconds, on the clock WASAPI stamps packets with
  LARGE_INTEGER c, f;
  QueryPerformanceCounter(&c);
  QueryPerformanceFrequency(&f);
  return double(c.QuadPart) / double(f.QuadPart);
}

WAVEFORMATEX format() {
  WAVEFORMATEX w{};
  w.wFormatTag = WAVE_FORMAT_PCM;
  w.nChannels = 2;
  w.nSamplesPerSec = kRate;
  w.wBitsPerSample = 16;
  w.nBlockAlign = 4;
  w.nAvgBytesPerSec = kRate * 4;
  return w;
}

// ---- WAV files -----------------------------------------------------------------
bool writeWav(const std::string &path, const Pcm &pcm) {
  if (pcm.size() * 2 > 0xFFFFFF00ull - 44) return false;
  FILE *f = nullptr;
  if (fopen_s(&f, path.c_str(), "wb") != 0 || !f) return false;
  uint32_t bytes = uint32_t(pcm.size() * 2), riff = bytes + 36, sixteen = 16;
  WAVEFORMATEX w = format();
  fwrite("RIFF", 1, 4, f);
  fwrite(&riff, 4, 1, f);
  fwrite("WAVEfmt ", 1, 8, f);
  fwrite(&sixteen, 4, 1, f);
  fwrite(&w, 16, 1, f);
  fwrite("data", 1, 4, f);
  fwrite(&bytes, 4, 1, f);
  fwrite(pcm.data(), 1, bytes, f);
  bool ok = ferror(f) == 0;
  if (fclose(f) != 0) ok = false;
  if (!ok) DeleteFileA(path.c_str());
  return ok;
}

// Only the files written above (a 44-byte header, 48 kHz 16-bit stereo).
std::shared_ptr<const Pcm> readWav(const std::string &path) {
  FILE *f = nullptr;
  if (fopen_s(&f, path.c_str(), "rb") != 0 || !f) return nullptr;
  uint8_t h[44];
  auto out = std::make_shared<Pcm>();
  WAVEFORMATEX w = format();
  if (fread(h, 1, 44, f) == 44 && !memcmp(h, "RIFF", 4) && !memcmp(h + 20, &w, 16) && !memcmp(h + 36, "data", 4)) {
    _fseeki64(f, 0, SEEK_END);
    long long left = _ftelli64(f) - 44;
    uint32_t bytes;
    memcpy(&bytes, h + 40, 4);
    if (left > 0) {
      out->resize(size_t(std::min<long long>(left, bytes)) / 4 * 2);
      _fseeki64(f, 44, SEEK_SET);
      out->resize(fread(out->data(), 4, out->size() / 2, f) * 2);
    }
  }
  fclose(f);
  return out->empty() ? nullptr : out;
}

// The sound at a place between two samples; silence outside it.
void at(const Pcm &p, double pos, float &l, float &r) {
  l = r = 0.f;
  if (pos < 0) return;
  size_t i = size_t(pos), n = p.size() / 2;
  if (i + 1 >= n) return;
  float k = float(pos - double(i));
  l = float(p[i * 2]) + (float(p[i * 2 + 2]) - float(p[i * 2])) * k;
  r = float(p[i * 2 + 1]) + (float(p[i * 2 + 3]) - float(p[i * 2 + 1])) * k;
}
int16_t clip16(float v) { return int16_t(v < -32768.f ? -32768.f : (v > 32767.f ? 32767.f : v)); }

// ---- Recording -----------------------------------------------------------------
struct Mark { double wall; float clip; };
struct Take {
  std::atomic<int> state{0}; // 0 recording, 1 save, 2 drop
  std::string path;          // set before state 1, as are marks and duration
  std::vector<Mark> marks;
  float duration = 0;
  Pcm pcm;
  double start = 0;          // clock at pcm[0]
  bool capture = false;      // the radio, not a clip: set before state 1
  std::atomic<bool> heard{false};
  std::atomic<int> done{0};  // 1 saved, 2 not
};
std::shared_ptr<Take> g_take;
std::atomic<int> g_threads{0};
std::atomic<bool> g_quit{false};

#ifndef _WIN32
#include "linux/sound_linux.inc"
#else
// Windows hands the loopback client over through a callback on its own thread.
struct Activated : IActivateAudioInterfaceCompletionHandler, IAgileObject {
  std::atomic<ULONG> refs{1};
  HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  virtual ~Activated() { CloseHandle(done); }
  ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
  ULONG STDMETHODCALLTYPE Release() override {
    ULONG n = --refs;
    if (!n) delete this;
    return n;
  }
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
    if (id == __uuidof(IUnknown) || id == __uuidof(IActivateAudioInterfaceCompletionHandler))
      *out = static_cast<IActivateAudioInterfaceCompletionHandler *>(this);
    else if (id == __uuidof(IAgileObject))
      *out = static_cast<IAgileObject *>(this);
    else {
      *out = nullptr;
      return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE ActivateCompleted(IActivateAudioInterfaceAsyncOperation *) override {
    SetEvent(done);
    return S_OK;
  }
};

HRESULT openLoopback(IAudioClient **client) {
  AUDIOCLIENT_ACTIVATION_PARAMS p{};
  p.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
  p.ProcessLoopbackParams.TargetProcessId = GetCurrentProcessId();
  p.ProcessLoopbackParams.ProcessLoopbackMode = PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE;
  PROPVARIANT v{};
  v.vt = VT_BLOB;
  v.blob.cbSize = sizeof(p);
  v.blob.pBlobData = reinterpret_cast<BYTE *>(&p);
  auto *h = new Activated;
  IActivateAudioInterfaceAsyncOperation *op = nullptr;
  HRESULT hr = ActivateAudioInterfaceAsync(VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK, __uuidof(IAudioClient), &v, h, &op);
  if (SUCCEEDED(hr)) {
    if (WaitForSingleObject(h->done, 3000) != WAIT_OBJECT_0) hr = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
    else {
      HRESULT got = E_FAIL;
      IUnknown *u = nullptr;
      hr = op->GetActivateResult(&got, &u);
      if (SUCCEEDED(hr)) hr = got;
      if (SUCCEEDED(hr)) hr = u ? u->QueryInterface(__uuidof(IAudioClient), reinterpret_cast<void **>(client)) : E_POINTER;
      if (u) u->Release();
    }
  }
  if (op) op->Release();
  h->Release();
  return hr;
}

void record(Take &t) {
  IAudioClient *client = nullptr;
  IAudioCaptureClient *cap = nullptr;
  HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  const char *step = "open";
  HRESULT hr = openLoopback(&client);
  if (SUCCEEDED(hr)) {
    WAVEFORMATEX w = format();
    step = "start";
    hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                            AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM,
                            2000000, 0, &w, nullptr); // 0.2 s
    if (SUCCEEDED(hr)) hr = client->SetEventHandle(ev);
    if (SUCCEEDED(hr)) hr = client->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void **>(&cap));
    if (SUCCEEDED(hr)) hr = client->Start();
  }
  if (FAILED(hr)) game::log("sound: this clip records without sound (%s failed, %08X)", step, unsigned(hr));
  while (SUCCEEDED(hr) && t.state == 0 && !g_quit) {
    WaitForSingleObject(ev, 50);
    UINT32 frames = 0;
    while (SUCCEEDED(cap->GetNextPacketSize(&frames)) && frames) {
      BYTE *data = nullptr;
      DWORD flags = 0;
      UINT64 pos = 0, stamp = 0; // stamp: when its first sample played, in 100 ns
      if (FAILED(cap->GetBuffer(&data, &frames, &flags, &pos, &stamp))) break;
      double when = stamp && !(flags & AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR) ? double(stamp) * 1e-7
                                                                            : clockNow() - double(frames) / kRate;
      if (t.pcm.empty()) t.start = when;
      t.heard = true;
      // A gap (nothing was playing): silence up to where this packet belongs.
      double behind = (when - t.start) * kRate - double(t.pcm.size() / 2);
      if (behind > kRate * 0.03 && behind < kRate * 3600.0) t.pcm.resize(t.pcm.size() + size_t(behind) * 2, 0);
      const int16_t *s = reinterpret_cast<const int16_t *>(data);
      if (flags & AUDCLNT_BUFFERFLAGS_SILENT) t.pcm.resize(t.pcm.size() + size_t(frames) * 2, 0);
      else t.pcm.insert(t.pcm.end(), s, s + size_t(frames) * 2);
      cap->ReleaseBuffer(frames);
    }
  }
  if (client) client->Stop();
  if (cap) cap->Release();
  if (client) client->Release();
  CloseHandle(ev);
}

#endif // _WIN32

// The weapon wheel (or anything else that slows the game) is heard while clip
// time barely moves: its own sounds, and the world slowed down, in chopped-up
// bits. Those stretches of clip time, from the marks.
struct Stretch { float from, to; };
std::vector<Stretch> slowed(const std::vector<Mark> &marks) {
  std::vector<Stretch> out;
  for (size_t i = 1; i < marks.size(); ++i) {
    auto slow = [&](size_t k) { // this tick took much longer than the clip moved on
      return k < marks.size() && double(marks[k].clip - marks[k - 1].clip) < (marks[k].wall - marks[k - 1].wall) * 0.6;
    };
    if (!slow(i)) continue;
    size_t last = i;
    for (size_t k = i + 1; k < marks.size() && k <= last + 2; ++k)
      if (slow(k)) last = k;
    const Mark &a = marks[i - 1], &b = marks[last];
    // Not a single slow frame, not a paused game (no clip time passes: skipped as it is).
    if (b.wall - a.wall > 0.25 && b.clip - a.clip > 0.02f && b.clip - a.clip < 1.5f)
      out.push_back({a.clip - 0.06f, b.clip + 0.12f}); // the wheel's sounds start before the slowing and ring on after it
    i = last;
  }
  return out;
}

// Covered with what was heard just before, played backwards: the street goes on,
// and nothing in it can be made out twice.
void cover(Pcm &out, const Stretch &s) {
  const long long n = (long long)(out.size() / 2);
  long long a = std::max(0ll, (long long)(double(s.from) * kRate)), b = std::min(n, (long long)(double(s.to) * kRate));
  if (b <= a) return;
  const bool before = a >= kRate / 10;
  const long long len = std::min<long long>(kRate * 3 / 10, before ? a : n - b), fade = std::min<long long>(960, (b - a) / 2); // 0.3 s, 20 ms
  for (long long i = before ? a : b - 1; before ? i < b : i >= a; i += before ? 1 : -1) {
    const long long d = before ? i - a : b - 1 - i, left = b - a - 1 - d; // from the side it is copied from; to the other
    float k = left < fade && (before ? b < n : a > 0) ? float(left) / float(fade) : 1.f;
    long long at = len > 1 ? d % (2 * len) : 0;
    if (len > 1 && at >= len) at = 2 * len - 1 - at;
    const long long from = before ? a - 1 - at : b + at;
    for (int c = 0; c < 2; ++c) {
      const float copy = len > 1 ? float(out[size_t(from * 2 + c)]) : 0.f;
      int16_t &o = out[size_t(i * 2 + c)];
      o = clip16(copy * k + float(o) * (1.f - k));
    }
  }
}

// Laid out on clip time, which stands still while the game is paused: the sound
// runs on unbroken, and only where the two have come apart does it skip.
Pcm onClipTime(const Take &t) {
  Pcm out(size_t(double(t.duration) * kRate) * 2, 0);
  const size_t n = out.size() / 2;
  if (t.pcm.empty() || t.marks.empty()) return out;
  double from = 0;     // where in the take the next sample is
  bool have = false;
  size_t since = 0;    // samples since the last skip, faded in
  size_t next = 0;
  for (size_t i = 0; i < n; ++i) {
    const double clip = double(i) / kRate;
    if (next < t.marks.size() && t.marks[next].clip <= clip) {
      while (next < t.marks.size() && t.marks[next].clip <= clip) ++next;
      const Mark &m = t.marks[next - 1];
      double should = (m.wall + (clip - m.clip) - t.start) * kRate;
      if (!have || fabs(should - from) > kRate * 0.06) {
        from = should;
        since = 0;
        have = true;
      }
    }
    if (!have) continue;
    float l, r, k = std::min(1.f, float(since++) / 240.f); // 5 ms
    at(t.pcm, from, l, r);
    out[i * 2] = clip16(l * k);
    out[i * 2 + 1] = clip16(r * k);
    from += 1.0;
  }
  if (!t.capture)
    for (const Stretch &s : slowed(t.marks)) cover(out, s);
  return out;
}

DWORD WINAPI recordThread(void *arg) {
  {
    std::unique_ptr<std::shared_ptr<Take>> own(static_cast<std::shared_ptr<Take> *>(arg));
    Take &t = **own;
    HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    record(t);
    while (t.state == 0 && !g_quit) Sleep(20);
    if (t.state == 1) {
      if (!t.pcm.empty()) {
        Pcm out = onClipTime(t);
        int peak = 0;
        for (int16_t s : out) peak = std::max(peak, abs(int(s)));
        const bool silent = t.capture && peak < 100; // the radio never came on
        bool ok = !silent && writeWav(t.path, out);
        t.done = ok ? 1 : 2;
        game::log("sound: %s, %.2f s recorded, loudest %.0f%%%s", ok ? "saved" : "couldn't be written",
                  double(t.pcm.size() / 2) / kRate, peak / 327.67, peak ? "" : " (nothing heard from the game)");
      } else {
        game::log("sound: nothing arrived for this clip");
      }
    }
    if (!t.done) t.done = 2;
    if (SUCCEEDED(co)) CoUninitialize();
  }
  --g_threads;
  return 0;
}

// ---- Playback ------------------------------------------------------------------
struct Player {
  std::mutex lock;
  std::shared_ptr<const Pcm> pcm, radio;
  double want = 0, wantAt = 0; // the playhead (samples), and when that was
  float rate = 1, volume = 1, radioVolume = 0;
};
Player g_player;
std::atomic<bool> g_playerUp{false};
std::map<std::string, std::shared_ptr<const Pcm>> g_loaded; // script thread only

void fill(int16_t *out, UINT32 frames, double lead, double &pos, std::shared_ptr<const Pcm> &cur,
          std::shared_ptr<const Pcm> &curRadio, float &gain, float &radioGain) {
  std::shared_ptr<const Pcm> pcm, radio;
  double want, age;
  float rate, volume, radioVolume;
  {
    std::lock_guard<std::mutex> g(g_player.lock);
    pcm = g_player.pcm;
    radio = g_player.radio;
    radioVolume = g_player.radioVolume;
    rate = g_player.rate;
    volume = g_player.volume;
    want = g_player.want;
    age = clockNow() - g_player.wantAt;
  }
  bool on = (pcm || radio) && age < 0.25; // no call for a while: paused, loading or closed
  double ideal = want + (age + lead) * kRate * rate;
  double off = ideal - pos;
  bool jump = on && (pcm != cur || radio != curRadio || fabs(off) > kRate * 0.12);
  if (jump && ((gain < 0.001f && radioGain < 0.001f) || (!cur && !curRadio))) {
    pos = ideal;
    cur = pcm;
    curRadio = radio;
    gain = radioGain = 0.f;
    off = 0;
    jump = false;
  }
  // Fade out before a jump, then start again at the new place.
  const float target = on && !jump ? volume : 0.f, radioTarget = on && !jump ? radioVolume : 0.f, step = 1.f / 240.f;
  // Small drift is made up by playing a touch faster or slower.
  double adv = rate * (1.0 + std::max(-0.02, std::min(0.02, off / kRate * 0.5)));
  for (UINT32 i = 0; i < frames; ++i) {
    gain += std::max(-step, std::min(step, target - gain));
    radioGain += std::max(-step, std::min(step, radioTarget - radioGain));
    float l = 0, r = 0, rl = 0, rr = 0;
    if (cur && gain > 0.f) at(*cur, pos, l, r);
    if (curRadio && radioGain > 0.f) at(*curRadio, pos, rl, rr);
    out[i * 2] = clip16(l * gain + rl * radioGain);
    out[i * 2 + 1] = clip16(r * gain + rr * radioGain);
    pos += adv;
  }
}

#ifdef _WIN32
// Our own playback is a session apart from the game's, so muting that spares it.
const GUID kSession = {0x6b0f3c52, 0x94d1, 0x4e0b, {0xa7, 0x35, 0x1c, 0x5e, 0x88, 0x2f, 0xd0, 0x41}};
const wchar_t kSessionText[] = L"6B0F3C52-94D1-4E0B-A735-1C5E882FD041";

void playLoop() {
  IMMDeviceEnumerator *en = nullptr;
  IMMDevice *dev = nullptr;
  IAudioClient *client = nullptr;
  IAudioRenderClient *ren = nullptr;
  HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  WAVEFORMATEX w = format();
  UINT32 size = 0;
  HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en));
  if (SUCCEEDED(hr)) hr = en->GetDefaultAudioEndpoint(eRender, eConsole, &dev);
  if (SUCCEEDED(hr)) hr = dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void **>(&client));
  if (SUCCEEDED(hr))
    hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                            AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                                AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                            500000, 0, &w, &kSession); // 50 ms
  if (SUCCEEDED(hr)) hr = client->SetEventHandle(ev);
  if (SUCCEEDED(hr)) hr = client->GetBufferSize(&size);
  if (SUCCEEDED(hr)) hr = client->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void **>(&ren));
  if (SUCCEEDED(hr)) hr = client->Start();
  if (FAILED(hr)) game::log("sound: can't play in the editor (%08X)", unsigned(hr));
  double pos = 0, idleSince = clockNow();
  std::shared_ptr<const Pcm> cur, curRadio;
  float gain = 0, radioGain = 0;
  while (SUCCEEDED(hr) && !g_quit) {
    WaitForSingleObject(ev, 100);
    UINT32 queued = 0;
    hr = client->GetCurrentPadding(&queued); // fails when the device goes away
    if (FAILED(hr) || queued >= size) continue;
    BYTE *data = nullptr;
    if (FAILED(hr = ren->GetBuffer(size - queued, &data))) continue;
    fill(reinterpret_cast<int16_t *>(data), size - queued, double(queued) / kRate, pos, cur, curRadio, gain, radioGain);
    ren->ReleaseBuffer(size - queued, 0);
    if (gain > 0.f || radioGain > 0.f) idleSince = clockNow();
    else if (clockNow() - idleSince > 10.0) break; // play() starts it again
  }
  if (client) client->Stop();
  if (ren) ren->Release();
  if (client) client->Release();
  if (dev) dev->Release();
  if (en) en->Release();
  CloseHandle(ev);
  if (FAILED(hr))
    for (int i = 0; i < 40 && !g_quit; ++i) Sleep(50); // don't hammer a missing device
}

#endif // _WIN32

DWORD WINAPI playThread(void *) {
  HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  playLoop();
  if (SUCCEEDED(co)) CoUninitialize();
  g_playerUp = false;
  --g_threads;
  return 0;
}

std::shared_ptr<const Pcm> loaded(const std::string &file) {
  if (file.empty()) return nullptr;
  auto it = g_loaded.find(file);
  if (it != g_loaded.end()) return it->second;
  auto pcm = readWav(file);
  g_loaded[file] = pcm; // null too: a clip without sound isn't looked for every frame
  return pcm;
}

// ---- Keeping the game quiet ----
std::atomic<bool> g_mute{false}, g_muteUp{false}, g_recover{false};
std::string muteFlag() { return paths::sub("Temp") + "\\game_muted.flag"; }

#ifdef _WIN32
// Mutes (or gives back) every sound session of this process but ours, on every
// device. `all`: give back also those we have no note of. Returns how many changed.
int setMuted(bool mute, bool all, std::vector<std::wstring> &ours) {
  int changed = 0;
  IMMDeviceEnumerator *en = nullptr;
  IMMDeviceCollection *devs = nullptr;
  UINT count = 0;
  if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en))) &&
      SUCCEEDED(en->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &devs)))
    devs->GetCount(&count);
  for (UINT d = 0; d < count; ++d) {
    IMMDevice *dev = nullptr;
    IAudioSessionManager2 *mgr = nullptr;
    IAudioSessionEnumerator *list = nullptr;
    int n = 0;
    if (SUCCEEDED(devs->Item(d, &dev)) &&
        SUCCEEDED(dev->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, reinterpret_cast<void **>(&mgr))) &&
        SUCCEEDED(mgr->GetSessionEnumerator(&list)))
      list->GetCount(&n);
    for (int i = 0; i < n; ++i) {
      IAudioSessionControl *c = nullptr;
      IAudioSessionControl2 *c2 = nullptr;
      ISimpleAudioVolume *vol = nullptr;
      DWORD pid = 0;
      LPWSTR id = nullptr;
      if (SUCCEEDED(list->GetSession(i, &c)) && SUCCEEDED(c->QueryInterface(IID_PPV_ARGS(&c2))) &&
          SUCCEEDED(c2->GetProcessId(&pid)) && pid == GetCurrentProcessId() &&
          SUCCEEDED(c2->GetSessionInstanceIdentifier(&id)) && id && SUCCEEDED(c->QueryInterface(IID_PPV_ARGS(&vol)))) {
        std::wstring name = id, up = name;
        for (wchar_t &ch : up) ch = wchar_t(towupper(ch));
        BOOL is = FALSE;
        vol->GetMute(&is);
        auto known = std::find(ours.begin(), ours.end(), name);
        if (up.find(kSessionText) != std::wstring::npos) {
          // ours: left alone
        } else if (mute && !is) {
          if (SUCCEEDED(vol->SetMute(TRUE, nullptr))) {
            ++changed;
            if (known == ours.end()) ours.push_back(name);
          }
        } else if (!mute && is && (all || known != ours.end())) {
          if (SUCCEEDED(vol->SetMute(FALSE, nullptr))) ++changed;
        }
      }
      if (id) CoTaskMemFree(id);
      if (vol) vol->Release();
      if (c2) c2->Release();
      if (c) c->Release();
    }
    if (list) list->Release();
    if (mgr) mgr->Release();
    if (dev) dev->Release();
  }
  if (devs) devs->Release();
  if (en) en->Release();
  return changed;
}

#endif // _WIN32

DWORD WINAPI muteThread(void *) {
  HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  std::vector<std::wstring> ours;
  // Windows remembers a program's mute: left on by a crash, undone here once the
  // game has a sound session again.
  for (int i = 0; g_recover && i < 1200 && !g_quit && !g_mute; ++i) {
    if (i % 10 == 0 && setMuted(false, true, ours)) {
      game::log("sound: the game was left muted last time; unmuted");
      DeleteFileA(muteFlag().c_str());
      break;
    }
    Sleep(100);
  }
  if (g_recover && g_mute) setMuted(false, true, ours); // so they count as muted by us below
  g_recover = false;
  bool noted = false;
  while (g_mute && !g_quit) {
    if (int n = setMuted(true, false, ours)) { // again and again: the game opens new sessions
      if (!noted) {
        HANDLE f = CreateFileA(muteFlag().c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
        game::log("sound: the live game is muted while the editor is open (%d sessions)", n);
      }
      noted = true;
    }
    for (int i = 0; i < 10 && g_mute && !g_quit; ++i) Sleep(25);
  }
  if (noted) {
    setMuted(false, false, ours);
    DeleteFileA(muteFlag().c_str());
  }
  if (SUCCEEDED(co)) CoUninitialize();
  g_muteUp = false;
  --g_threads;
  return 0;
}
void startMuteThread() {
  if (g_muteUp.exchange(true)) return;
  ++g_threads;
  if (HANDLE h = CreateThread(nullptr, 0, muteThread, nullptr, 0, nullptr)) CloseHandle(h);
  else {
    --g_threads;
    g_muteUp = false;
  }
}

} // namespace

void muteGame(bool on) { // every tick while the editor is open: restarts a thread that was just finishing
  g_mute = on;
  if (on) startMuteThread();
}
const GUID &session() { return kSession; }
void recoverMute() {
  if (GetFileAttributesA(muteFlag().c_str()) == INVALID_FILE_ATTRIBUTES) return;
  g_recover = true;
  startMuteThread();
}

std::string fileFor(const std::string &clipPath) {
  size_t dot = clipPath.find_last_of('.'), slash = clipPath.find_last_of("\\/");
  if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) return clipPath + ".wav";
  return clipPath.substr(0, dot) + ".wav";
}

bool has(const std::string &clipPath) {
  static std::string s_path;
  static ULONGLONG s_at = 0;
  static bool s_has = false;
  if (clipPath != s_path || GetTickCount64() >= s_at) {
    s_path = clipPath;
    s_at = GetTickCount64() + 1000;
    s_has = GetFileAttributesA(fileFor(clipPath).c_str()) != INVALID_FILE_ATTRIBUTES;
  }
  return s_has;
}

void startRecording() {
  dropRecording();
  auto take = std::make_shared<Take>();
  auto *arg = new std::shared_ptr<Take>(take);
  ++g_threads;
  HANDLE h = CreateThread(nullptr, 0, recordThread, arg, 0, nullptr);
  if (!h) {
    --g_threads;
    delete arg;
    return;
  }
  CloseHandle(h);
  g_take = take;
}

void mark(float clipTime) {
  if (!g_take) return;
  std::vector<Mark> &m = g_take->marks;
  while (!m.empty() && m.back().clip > clipTime) m.pop_back(); // clip time was put back a little
  m.push_back({clockNow(), clipTime});
}

void stopRecording(const std::string &clipPath, float duration) {
  if (!g_take) return;
  g_take->path = fileFor(clipPath);
  g_take->duration = duration;
  g_take->state = 1; // the thread takes it from here
  g_take.reset();
}

bool heard() { return g_take && g_take->heard; }

std::shared_ptr<const std::atomic<int>> stopCapture(const std::string &file, float duration) {
  if (!g_take) return std::make_shared<std::atomic<int>>(2);
  auto take = g_take;
  g_take.reset();
  take->path = file;
  take->duration = duration;
  take->capture = true;
  take->state = 1;
  return std::shared_ptr<const std::atomic<int>>(take, &take->done);
}

void forget(const std::string &file) { g_loaded.erase(file); }

void dropRecording() {
  if (g_take) g_take->state = 2;
  g_take.reset();
}

void play(const std::string &clipPath, float t, float speed, float volume, const std::string &radio, float radioVolume) {
  auto pcm = loaded(fileFor(clipPath)), extra = loaded(radio);
  {
    std::lock_guard<std::mutex> g(g_player.lock);
    g_player.pcm = pcm;
    g_player.radio = extra;
    g_player.radioVolume = radioVolume;
    g_player.want = double(t) * kRate;
    g_player.wantAt = clockNow();
    g_player.rate = speed;
    g_player.volume = volume;
  }
  if ((!pcm && !extra) || g_playerUp.exchange(true)) return;
  ++g_threads;
  if (HANDLE h = CreateThread(nullptr, 0, playThread, nullptr, 0, nullptr)) CloseHandle(h);
  else {
    --g_threads;
    g_playerUp = false;
  }
}

void stop() {
  std::lock_guard<std::mutex> g(g_player.lock);
  g_player.wantAt = 0;
}

void release() {
  std::lock_guard<std::mutex> g(g_player.lock);
  g_player.pcm.reset();
  g_player.radio.reset();
  g_loaded.clear();
}

bool mix(const std::vector<Segment> &segments, const std::string &wavPath) {
  Pcm out;
  bool any = false;
  double end = 0; // summed in seconds, so rounding never adds up over many clips
  for (const Segment &s : segments) {
    const double from = std::max(0.0, end - s.overlap);
    end = from + s.seconds;
    const size_t first = size_t(from * kRate + 0.5), last = size_t(end * kRate + 0.5);
    if (last <= first) continue;
    if (last * 2 > out.size()) out.resize(last * 2, 0);
    auto pcm = s.volume > 0.f ? readWav(fileFor(s.clipPath)) : nullptr;
    auto radio = s.radioVolume > 0.f && !s.radio.empty() ? readWav(s.radio) : nullptr;
    if (!pcm && !radio) continue;
    any = true;
    const size_t n = last - first;
    for (size_t i = 0; i < n; ++i) {
      float l = 0, r = 0, rl = 0, rr = 0;
      const double film = double(i) / kRate;
      const double place = (s.warp ? s.warp->clipAt(film) : double(s.from) + film * s.speed) * kRate;
      if (pcm) at(*pcm, place, l, r);
      if (radio) at(*radio, place, rl, rr);
      l = l * s.volume + rl * s.radioVolume;
      r = r * s.volume + rr * s.radioVolume;
      float k = std::min(1.f, float(std::min(i, n - 1 - i)) / 240.f); // no click at a cut
      k *= film::fadeGain(film, s.seconds, s.fadeIn, s.fadeOut);
      int16_t *o = &out[(first + i) * 2]; // in a crossfade, on top of the end of the last one
      o[0] = clip16(o[0] + l * k);
      o[1] = clip16(o[1] + r * k);
    }
  }
  return any && writeWav(wavPath, out);
}

void shutdown() {
  g_quit = true;
  for (int i = 0; i < 30 && g_threads > 0; ++i) Sleep(10);
}

} // namespace ve::sound
