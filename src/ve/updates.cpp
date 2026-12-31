// ViceEditor - update check (see updates.h).
#include "updates.h"
#include "game.h"
#include "paths.h"
#include "version.h"

#include <windows.h>
#ifdef _WIN32
#include <winhttp.h>
#else
#include "linux/platform.h"
#endif

#include <atomic>
#include <cstdio>
#include <mutex>

namespace ve::updates {
namespace {

std::mutex g_lock;
std::string g_newer;

bool parse(std::string s, int v[3]) {
  if (!s.empty() && (s[0] == 'v' || s[0] == 'V')) s.erase(0, 1);
  if (s.size() > 20 || s.find_first_not_of("0123456789.") != std::string::npos) return false; // it is shown on screen
  char extra = 0;
  return sscanf(s.c_str(), "%6d.%6d.%6d%c", &v[0], &v[1], &v[2], &extra) == 3;
}

DWORD WINAPI ask(void *self) {
  const std::string tag = tagIn(fetchLatest(L"/repos/ttolerantss/ViceEditor/releases/latest"));
  if (isNewer(tag, VICEEDITOR_VERSION)) {
    std::lock_guard<std::mutex> l(g_lock);
    g_newer = tag[0] == 'v' || tag[0] == 'V' ? tag.substr(1) : tag;
  }
#ifdef _WIN32
  // The plugin may be unloaded meanwhile: hold it until this thread is out of it.
  if (self) FreeLibraryAndExitThread(static_cast<HMODULE>(self), 0);
#endif
  return 0;
}

} // namespace

bool isNewer(const std::string &tag, const std::string &current) {
  int a[3], b[3];
  const size_t dash = current.find('-'); // "0.1.4-test1": a test build, older than 0.1.4
  if (!parse(tag, a) || !parse(current.substr(0, dash), b)) return false;
  for (int i = 0; i < 3; ++i)
    if (a[i] != b[i]) return a[i] > b[i];
  return dash != std::string::npos;
}

std::string tagIn(const std::string &json) {
  static const char kKey[] = "\"tag_name\"";
  size_t p = json.find(kKey);
  if (p == std::string::npos) return "";
  p = json.find_first_not_of(" \t\r\n", p + sizeof(kKey) - 1);
  if (p == std::string::npos || json[p] != ':') return "";
  p = json.find_first_not_of(" \t\r\n", p + 1);
  if (p == std::string::npos || json[p] != '"') return "";
  const size_t end = json.find('"', p + 1);
  return end == std::string::npos ? "" : json.substr(p + 1, end - p - 1);
}

std::string fetchLatest(const wchar_t *path) {
  std::string out;
#ifndef _WIN32
  if (lnx::onPengvin()) return out; // no network for mods there, unless they ask for it
  if (!lnx::run({"curl", "-fsS", "--max-time", "10", "--max-filesize", "65536", "-A", "ViceEditor", "-H", "Accept: application/vnd.github+json",
                 "https://api.github.com" + lnx::posix(path)}, &out))
    out.clear();
#else
  HINTERNET s = WinHttpOpen(L"ViceEditor", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
  if (!s) return out;
  WinHttpSetTimeouts(s, 5000, 5000, 5000, 5000);
  HINTERNET c = WinHttpConnect(s, L"api.github.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
  HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", path, nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE) : nullptr;
  if (r && WinHttpSendRequest(r, L"Accept: application/vnd.github+json", DWORD(-1), nullptr, 0, 0, 0) &&
      WinHttpReceiveResponse(r, nullptr)) {
    DWORD status = 0, size = sizeof(status);
    WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &size, nullptr);
    char buf[4096];
    DWORD n = 0;
    while (status == 200 && out.size() < 65536 && WinHttpReadData(r, buf, sizeof(buf), &n) && n) out.append(buf, n);
  }
  if (r) WinHttpCloseHandle(r);
  if (c) WinHttpCloseHandle(c);
  WinHttpCloseHandle(s);
#endif
  return out;
}

void start() {
  static bool s_asked = false;
  if (s_asked) return;
  s_asked = true;
  if (paths::iniInt("CheckForUpdates", 1) != 1) return;
  HMODULE self = nullptr;
#ifdef _WIN32
  GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCSTR>(&ask), &self);
#endif
  HANDLE t = CreateThread(nullptr, 0, ask, self, 0, nullptr);
  if (t) CloseHandle(t);
#ifdef _WIN32
  else if (self) FreeLibrary(self);
#endif
}

std::string newer() {
  std::lock_guard<std::mutex> l(g_lock);
  static bool s_logged = false;
  if (!g_newer.empty() && !s_logged) {
    s_logged = true;
    game::log("update: %s is out, this is %s", g_newer.c_str(), VICEEDITOR_VERSION);
  }
  return g_newer;
}

} // namespace ve::updates
