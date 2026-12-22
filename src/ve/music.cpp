// ViceEditor - music in the editor's menus (see music.h).
#include "music.h"
#include "paths.h"
#include "sound.h"

#include <windows.h>
#include <audioclient.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mmdeviceapi.h>
#include <propvarutil.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "ole32.lib")

namespace game {
void log(const char *fmt, ...);
}

namespace ve::music {
namespace {

std::atomic<bool> g_on{false}, g_quit{false}, g_up{false};
std::atomic<float> g_volume{0.4f};
// Where the last track was left (the player's thread only, one at a time).
std::wstring g_track;
LONGLONG g_at = 0; // 100 ns

template <class T> void drop(T *&p) {
  if (p) p->Release();
  p = nullptr;
}

std::vector<std::wstring> tracks() {
  std::vector<std::wstring> out;
  const std::string dir = paths::sub("Music");
  std::wstring w(size_t(MultiByteToWideChar(CP_ACP, 0, dir.c_str(), -1, nullptr, 0)), L'\0');
  MultiByteToWideChar(CP_ACP, 0, dir.c_str(), -1, &w[0], int(w.size()));
  w.resize(wcslen(w.c_str()));
  WIN32_FIND_DATAW fd;
  HANDLE h = FindFirstFileW((w + L"\\*").c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) return out;
  do {
    if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
    const wchar_t *dot = wcsrchr(fd.cFileName, L'.');
    if (!dot) continue;
    for (const wchar_t *e : {L".mka", L".mp3", L".m4a", L".aac", L".flac", L".wav", L".wma"})
      if (!_wcsicmp(dot, e)) out.push_back(w + L"\\" + fd.cFileName);
  } while (FindNextFileW(h, &fd));
  FindClose(h);
  return out;
}

// The file, decoded: 16-bit where the decoder offers it, else float.
bool openTrack(const std::wstring &path, IMFSourceReader **out, WAVEFORMATEX &w) {
  IMFSourceReader *r = nullptr;
  if (FAILED(MFCreateSourceReaderFromURL(path.c_str(), nullptr, &r))) return false;
  const DWORD s = DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
  r->SetStreamSelection(DWORD(MF_SOURCE_READER_ALL_STREAMS), FALSE);
  HRESULT hr = r->SetStreamSelection(s, TRUE);
  bool ok = false;
  for (const GUID &sub : {MFAudioFormat_PCM, MFAudioFormat_Float}) {
    if (FAILED(hr) || ok) break;
    IMFMediaType *t = nullptr, *got = nullptr;
    if (SUCCEEDED(MFCreateMediaType(&t))) {
      t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
      t->SetGUID(MF_MT_SUBTYPE, sub);
      if (sub == MFAudioFormat_PCM) t->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
      if (SUCCEEDED(r->SetCurrentMediaType(s, nullptr, t)) && SUCCEEDED(r->GetCurrentMediaType(s, &got))) {
        w = WAVEFORMATEX{};
        const bool pcm = sub == MFAudioFormat_PCM;
        w.wFormatTag = pcm ? WAVE_FORMAT_PCM : WAVE_FORMAT_IEEE_FLOAT;
        w.nChannels = WORD(MFGetAttributeUINT32(got, MF_MT_AUDIO_NUM_CHANNELS, 0));
        w.nSamplesPerSec = MFGetAttributeUINT32(got, MF_MT_AUDIO_SAMPLES_PER_SECOND, 0);
        w.wBitsPerSample = WORD(MFGetAttributeUINT32(got, MF_MT_AUDIO_BITS_PER_SAMPLE, 0));
        w.nBlockAlign = WORD(w.nChannels * w.wBitsPerSample / 8);
        w.nAvgBytesPerSec = w.nSamplesPerSec * w.nBlockAlign;
        ok = w.nSamplesPerSec && (w.nChannels == 1 || w.nChannels == 2) && w.wBitsPerSample == (pcm ? 16 : 32);
      }
    }
    drop(t);
    drop(got);
  }
  if (!ok) drop(r);
  *out = r;
  return ok;
}

enum class End { Finished, Stopped, BadFile, NoDevice };

// Plays one track from g_at, until it ends or the menus close and it has faded out.
End playTrack(const std::wstring &path) {
  IMFSourceReader *reader = nullptr;
  WAVEFORMATEX w{};
  if (!openTrack(path, &reader, w)) return End::BadFile;
  if (g_at > 0) {
    PROPVARIANT v;
    InitPropVariantFromInt64(g_at, &v);
    if (FAILED(reader->SetCurrentPosition(GUID_NULL, v))) g_at = 0;
    PropVariantClear(&v);
  }
  IMMDeviceEnumerator *en = nullptr;
  IMMDevice *dev = nullptr;
  IAudioClient *client = nullptr;
  IAudioRenderClient *ren = nullptr;
  UINT32 size = 0;
  HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en));
  if (SUCCEEDED(hr)) hr = en->GetDefaultAudioEndpoint(eRender, eConsole, &dev);
  if (SUCCEEDED(hr)) hr = dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void **>(&client));
  if (SUCCEEDED(hr))
    hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                            AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY, 2000000, 0, &w,
                            &sound::session());
  if (SUCCEEDED(hr)) hr = client->GetBufferSize(&size);
  if (SUCCEEDED(hr)) hr = client->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void **>(&ren));
  if (SUCCEEDED(hr)) hr = client->Start();
  End end = SUCCEEDED(hr) ? End::Finished : End::NoDevice;

  std::vector<uint8_t> have;
  size_t used = 0;
  bool ended = false, any = false;
  float gain = 0;
  const float step = 1.f / (float(w.nSamplesPerSec) * 1.2f); // full to silent in 1.2 s
  while (SUCCEEDED(hr)) {
    if (g_quit || (!g_on && gain <= 0.f)) { end = End::Stopped; break; }
    if (used >= have.size() && !ended) { // decode the next piece
      have.clear();
      used = 0;
      DWORD flags = 0;
      LONGLONG ts = 0;
      IMFSample *smp = nullptr;
      IMFMediaBuffer *buf = nullptr;
      HRESULT rd = reader->ReadSample(DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM), 0, nullptr, &flags, &ts, &smp);
      BYTE *p = nullptr;
      DWORD n = 0;
      if (SUCCEEDED(rd) && smp && SUCCEEDED(smp->ConvertToContiguousBuffer(&buf)) && SUCCEEDED(buf->Lock(&p, nullptr, &n))) {
        have.assign(p, p + n - n % w.nBlockAlign);
        buf->Unlock();
        any = any || n > 0;
        g_at = ts;
      }
      drop(buf);
      drop(smp);
      if (FAILED(rd) || (flags & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR))) ended = true;
      if (have.empty() && !ended) continue;
    }
    UINT32 queued = 0;
    if (FAILED(hr = client->GetCurrentPadding(&queued))) { end = End::NoDevice; break; }
    if (used >= have.size()) { // the end: let what is queued play out
      if (!queued) { end = any ? End::Finished : End::BadFile; break; }
      Sleep(10);
      continue;
    }
    UINT32 n = std::min<UINT32>(size - queued, UINT32((have.size() - used) / w.nBlockAlign));
    if (!n) { Sleep(20); continue; }
    BYTE *out = nullptr;
    if (FAILED(hr = ren->GetBuffer(n, &out))) { end = End::NoDevice; break; }
    const uint8_t *in = have.data() + used;
    const float vol = g_volume;
    for (UINT32 i = 0; i < n; ++i) {
      gain = g_on ? std::min(1.f, gain + step) : std::max(0.f, gain - step);
      const float k = gain * gain * vol;
      for (WORD c = 0; c < w.nChannels; ++c) {
        const size_t at = size_t(i) * w.nChannels + c;
        if (w.wBitsPerSample == 16) reinterpret_cast<int16_t *>(out)[at] = int16_t(float(reinterpret_cast<const int16_t *>(in)[at]) * k);
        else reinterpret_cast<float *>(out)[at] = reinterpret_cast<const float *>(in)[at] * k;
      }
    }
    ren->ReleaseBuffer(n, 0);
    used += size_t(n) * w.nBlockAlign;
  }
  if (end == End::Stopped && !g_quit) Sleep(220); // the faded tail that is still queued
  if (client) client->Stop();
  drop(ren);
  drop(client);
  drop(dev);
  drop(en);
  drop(reader);
  return end;
}

DWORD WINAPI thread(void *) {
  HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  if (SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) {
    std::vector<std::wstring> bad;
    static std::mt19937 rng{std::random_device{}()};
    while (g_on && !g_quit) {
      std::vector<std::wstring> list = tracks();
      list.erase(std::remove_if(list.begin(), list.end(),
                                [&](const std::wstring &t) { return std::find(bad.begin(), bad.end(), t) != bad.end(); }),
                 list.end());
      if (list.empty()) break;
      const bool resume = g_at > 0 && std::find(list.begin(), list.end(), g_track) != list.end();
      if (!resume) {
        if (list.size() > 1) list.erase(std::remove(list.begin(), list.end(), g_track), list.end()); // not twice in a row
        g_track = list[rng() % list.size()];
        g_at = 0;
      }
      const wchar_t *name = wcsrchr(g_track.c_str(), L'\\');
      game::log("music: %ls%s", name ? name + 1 : g_track.c_str(), resume ? " (from where it was)" : "");
      End e = playTrack(g_track);
      if (e == End::Stopped) break;
      g_at = 0;
      if (e == End::BadFile) {
        game::log("music: Windows can't play that file; skipped");
        bad.push_back(g_track);
      }
      if (e == End::NoDevice)
        for (int i = 0; i < 40 && g_on && !g_quit; ++i) Sleep(50);
    }
    MFShutdown();
  }
  if (SUCCEEDED(co)) CoUninitialize();
  // Nothing to play: don't start again at once.
  for (int i = 0; i < 60 && g_on && !g_quit; ++i) Sleep(50);
  g_up = false;
  return 0;
}

} // namespace

bool any() {
  static ULONGLONG s_at = 0;
  static bool s_any = false;
  if (GetTickCount64() >= s_at) {
    s_at = GetTickCount64() + 5000;
    s_any = !tracks().empty();
  }
  return s_any;
}

void play(float volume) {
  g_volume = std::max(0.f, std::min(1.f, volume));
  if (!any()) return;
  g_on = true;
  if (g_up.exchange(true)) return;
  if (HANDLE h = CreateThread(nullptr, 0, thread, nullptr, 0, nullptr)) CloseHandle(h);
  else g_up = false;
}

void stop() { g_on = false; }

void shutdown() {
  g_quit = true;
  g_on = false;
  for (int i = 0; i < 50 && g_up; ++i) Sleep(10);
}

} // namespace ve::music
