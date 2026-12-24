// ViceEditor - log file and crash notes (see logfile.h).
#include "logfile.h"
#include "game.h"

#include <windows.h>
#include <psapi.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>

namespace logfile {
namespace {

std::atomic<HANDLE> g_file{INVALID_HANDLE_VALUE};
std::once_flag g_once;
std::atomic<const char *> g_doing{"starting"};
void *g_vectored = nullptr;
LPTOP_LEVEL_EXCEPTION_FILTER g_before = nullptr;
DWORD g_script = 0;
uintptr_t g_from = 0, g_to = 0; // this .asi in memory

void put(const char *s, size_t n) {
  HANDLE f = g_file.load();
  DWORD done = 0;
  if (f != INVALID_HANDLE_VALUE) WriteFile(f, s, DWORD(n), &done, nullptr);
}

void open() {
  std::string dir = std::string(game::pluginDir()) + "ViceEditor";
  CreateDirectoryA(dir.c_str(), nullptr);
  dir += "\\ViceEditor";
  // A reload while the game runs carries on in the same file.
  char was[32] = "", now[32];
  snprintf(now, sizeof(now), "%lu", GetCurrentProcessId());
  GetEnvironmentVariableA("VICEEDITOR_LOG", was, sizeof(was));
  if (strcmp(was, now) != 0) {
    for (int i = 3; i > 0; --i)
      MoveFileExA((i > 1 ? dir + "." + std::to_string(i - 1) + ".log" : dir + ".log").c_str(),
                  (dir + "." + std::to_string(i) + ".log").c_str(), MOVEFILE_REPLACE_EXISTING);
    SetEnvironmentVariableA("VICEEDITOR_LOG", now);
  }
  // Append only, straight to the system: nothing is lost in a buffer when the game goes.
  g_file = CreateFileA((dir + ".log").c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
}

std::string viseRelease() { // from the bundle's manifest, beside the plugins folder
  char buf[1024] = "";
  FILE *f = nullptr;
  if (fopen_s(&f, (std::string(game::pluginDir()) + "..\\vise-bundle.json").c_str(), "rb") || !f) return "unknown";
  buf[fread(buf, 1, sizeof(buf) - 1, f)] = 0;
  fclose(f);
  char v[32] = "";
  const char *p = strstr(buf, "\"version\"");
  return p && sscanf_s(p, "\"version\" : \"%31[0-9A-Za-z.+-]\"", v, unsigned(sizeof(v))) == 1 ? v : "unknown";
}

// ---- Errors. No allocation and no C++ library locks from here on: the thread
// that failed may hold them.

const char *nameOf(DWORD code) {
  switch (code) {
  case EXCEPTION_ACCESS_VIOLATION: return "access violation";
  case EXCEPTION_STACK_OVERFLOW: return "stack overflow";
  case EXCEPTION_ILLEGAL_INSTRUCTION: return "illegal instruction";
  case EXCEPTION_PRIV_INSTRUCTION: return "privileged instruction";
  case EXCEPTION_IN_PAGE_ERROR: return "page could not be read";
  case EXCEPTION_INT_DIVIDE_BY_ZERO: return "division by zero";
  case 0xE06D7363: return "C++ exception";
  default: return nullptr;
  }
}

// "ViceEditor.asi+0x1234". Asks for the mapped file, not the loader, whose lock
// may be held.
void placeOf(uintptr_t at, char *out, size_t n) {
  MEMORY_BASIC_INFORMATION m{};
  char path[MAX_PATH] = "";
  if (!VirtualQuery(reinterpret_cast<void *>(at), &m, sizeof(m)) || m.State != MEM_COMMIT) {
    snprintf(out, n, "0x%llX (no code there)", static_cast<unsigned long long>(at));
    return;
  }
  const char *file = "code outside any file";
  if (m.Type == MEM_IMAGE && K32GetMappedFileNameA(GetCurrentProcess(), reinterpret_cast<void *>(at), path, MAX_PATH)) {
    const char *s = strrchr(path, '\\');
    file = s ? s + 1 : path;
  }
  snprintf(out, n, "%s+0x%llX", file, static_cast<unsigned long long>(at - reinterpret_cast<uintptr_t>(m.AllocationBase)));
}

bool ours(uintptr_t at) { return at >= g_from && at < g_to; }

void line(const char *s) {
  SYSTEMTIME t;
  GetLocalTime(&t);
  char b[640];
  const int n = snprintf(b, sizeof(b), "[%02d:%02d:%02d.%03d] %s\r\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, s);
  if (n > 0) put(b, size_t(n) < sizeof(b) ? size_t(n) : sizeof(b) - 1);
}

void describe(const char *head, const EXCEPTION_RECORD *r) {
  char at[320], b[560], how[64] = "";
  const char *name = nameOf(r->ExceptionCode);
  placeOf(reinterpret_cast<uintptr_t>(r->ExceptionAddress), at, sizeof(at));
  if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2)
    snprintf(how, sizeof(how), " %s 0x%llX", r->ExceptionInformation[0] == 1 ? "writing" : r->ExceptionInformation[0] == 8 ? "running" : "reading",
             static_cast<unsigned long long>(r->ExceptionInformation[1]));
  snprintf(b, sizeof(b), "%s: %s (0x%08lX)%s at %s, while %s", head, name ? name : "error", r->ExceptionCode, how, at,
           g_doing.load());
  line(b);
}

LONG CALLBACK onError(EXCEPTION_POINTERS *e) {
  const EXCEPTION_RECORD *r = e->ExceptionRecord;
  const DWORD code = r->ExceptionCode;
  if (!nameOf(code) || code == 0xE06D7363) return EXCEPTION_CONTINUE_SEARCH; // C++ ones are ordinary until nobody takes them
  const uintptr_t at = reinterpret_cast<uintptr_t>(r->ExceptionAddress);
  if (!ours(at) && GetCurrentThreadId() != g_script) return EXCEPTION_CONTINUE_SEARCH; // the game's own business
  static std::atomic<int> s_count{0};
  static std::atomic<uintptr_t> s_seen[12];
  for (const auto &s : s_seen)
    if (s.load() == at) return EXCEPTION_CONTINUE_SEARCH;
  const int i = s_count.fetch_add(1);
  if (i >= 12) return EXCEPTION_CONTINUE_SEARCH;
  s_seen[i] = at;
  if (code == EXCEPTION_STACK_OVERFLOW) { // hardly any stack left to write with
    static const char kMsg[] = "error: stack overflow in Vice Editor's script\r\n";
    put(kMsg, sizeof(kMsg) - 1);
  } else {
    describe("error (harmless if the log goes on)", r);
  }
  return EXCEPTION_CONTINUE_SEARCH;
}

void chain(const CONTEXT *from) {
  __try {
    CONTEXT c = *from;
    char at[320], b[360];
    for (int i = 0; i < 16 && c.Rip; ++i) {
      placeOf(uintptr_t(c.Rip), at, sizeof(at));
      snprintf(b, sizeof(b), "  %2d  %s%s", i, at, ours(uintptr_t(c.Rip)) ? "   <- Vice Editor" : "");
      line(b);
      DWORD64 base = 0, frame = 0;
      void *data = nullptr;
      if (RUNTIME_FUNCTION *f = RtlLookupFunctionEntry(c.Rip, &base, nullptr)) {
        RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, c.Rip, f, &c, &data, &frame, nullptr);
      } else { // a leaf, or a call to nowhere: the return address is on top
        c.Rip = *reinterpret_cast<DWORD64 *>(c.Rsp);
        c.Rsp += 8;
      }
    }
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    line("  (the rest of the stack can't be read)");
  }
}

LONG WINAPI onCrash(EXCEPTION_POINTERS *e) {
  static std::atomic<bool> s_once{false};
  if (!s_once.exchange(true)) {
    if (e->ExceptionRecord->ExceptionCode == EXCEPTION_STACK_OVERFLOW) {
      static const char kMsg[] = "THE GAME CRASHED: stack overflow\r\n";
      put(kMsg, sizeof(kMsg) - 1);
    } else {
      describe("THE GAME CRASHED", e->ExceptionRecord);
      line(GetCurrentThreadId() == g_script ? "on the thread that runs Vice Editor and other mods, through:" : "on one of the game's own threads, through:");
      chain(e->ContextRecord);
    }
    if (g_file.load() != INVALID_HANDLE_VALUE) FlushFileBuffers(g_file.load());
  }
  return g_before ? g_before(e) : EXCEPTION_CONTINUE_SEARCH;
}

} // namespace

std::string withoutUser(const std::string &s) {
  std::string out;
  for (size_t i = 0; i < s.size();) {
    const char *p = s.c_str() + i;
    if ((p[0] == '\\' || p[0] == '/') && _strnicmp(p + 1, "users", 5) == 0 && (p[6] == '\\' || p[6] == '/') && p[7]) {
      out.append(p, 7);
      out += "<user>";
      i += 7;
      while (i < s.size() && !strchr("\\/\"", s[i])) ++i;
    } else {
      out += s[i++];
    }
  }
  return out;
}

void write(const char *msg) {
  std::call_once(g_once, open);
  SYSTEMTIME t;
  GetLocalTime(&t);
  char at[24];
  snprintf(at, sizeof(at), "[%02d:%02d:%02d.%03d] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
  const std::string s = at + withoutUser(msg) + "\r\n";
  put(s.c_str(), s.size()); // one write, so lines from two threads can't mix
}

void start(const char *version, unsigned hook, unsigned gameBuild) {
  std::call_once(g_once, open);
  SYSTEMTIME t;
  GetLocalTime(&t);
  char b[512];
  const int n = snprintf(b, sizeof(b),
                         "Vice Editor %s, %04d-%02d-%02d %02d:%02d\r\nVISE %s (plugin interface %06X), game build %u%s\r\n"
                         "Reporting a problem? Send this file. Windows user names are left out; clip and project names are not.\r\n\r\n",
                         version, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, viseRelease().c_str(), hook, gameBuild,
                         gameBuild == 1794606036u ? " (1.0.2.1)" : gameBuild ? " (NOT 1.0.2.1)" : " (not recognised)");
  if (n > 0) put(b, size_t(n));
}

void watch() {
  g_script = GetCurrentThreadId();
  if (g_vectored) return;
  HMODULE me = nullptr;
  GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     reinterpret_cast<LPCSTR>(&onCrash), &me);
  MODULEINFO mi{};
  if (me && K32GetModuleInformation(GetCurrentProcess(), me, &mi, sizeof(mi))) {
    g_from = reinterpret_cast<uintptr_t>(mi.lpBaseOfDll);
    g_to = g_from + mi.SizeOfImage;
  }
  g_vectored = AddVectoredExceptionHandler(0, onError); // last: what the runner deals with never gets here
  g_before = SetUnhandledExceptionFilter(onCrash);
}

void unwatch() {
  if (!g_vectored) return;
  RemoveVectoredExceptionHandler(g_vectored);
  g_vectored = nullptr;
  // Someone may have put theirs in after ours: leave that one in place.
  LPTOP_LEVEL_EXCEPTION_FILTER now = SetUnhandledExceptionFilter(g_before);
  if (now != onCrash) SetUnhandledExceptionFilter(now);
}

void doing(const char *what) { g_doing = what; }

} // namespace logfile
