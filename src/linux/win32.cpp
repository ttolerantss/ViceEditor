// ViceEditor on Linux - the Windows calls of the shared sources (include/windows.h).
#include <windows.h>
#undef fopen

#include <cctype>
#include <cerrno>
#include <csignal>
#include <chrono>
#include <condition_variable>
#include <cwctype>
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <locale.h>
#include <memory>
#include <mutex>
#include <pthread.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "pengvin.h"
#include "platform.h"

namespace lnx {

bool onPengvin() { return pv::loaded(); }
std::string titleDir() {
  const pengvin_host_api_t *h = pv::host();
  return h && h->title_dir.data ? std::string(reinterpret_cast<const char *>(h->title_dir.data), h->title_dir.len) : std::string();
}

PlainNumbers::PlainNumbers() {
  static const locale_t plain = newlocale(LC_ALL_MASK, "C", nullptr);
  was_ = uselocale(plain);
}
PlainNumbers::~PlainNumbers() { uselocale(static_cast<locale_t>(was_)); }

std::string posix(const char *path) {
  std::string s = path ? path : "";
  for (char &c : s)
    if (c == '\\') c = '/';
  return s;
}
std::string posix(const wchar_t *path) {
  std::string s(size_t(WideCharToMultiByte(CP_UTF8, 0, path, -1, nullptr, 0, nullptr, nullptr)), '\0');
  WideCharToMultiByte(CP_UTF8, 0, path, -1, s.data(), int(s.size()), nullptr, nullptr);
  return posix(s.c_str());
}
FILE *openFile(const char *path, const char *mode) { return ::fopen(posix(path).c_str(), mode); }

std::vector<std::string> childEnv() {
  std::vector<std::string> out;
  for (char **e = environ; e && *e; ++e)
    if (strncmp(*e, "LD_PRELOAD=", 11) != 0) out.push_back(*e); // VISE is for the game, not for ffmpeg
  return out;
}

int spawn(const std::vector<std::string> &args, int in, int out, int err) {
  if (pv::loaded()) return pv::spawn(args, in, out, err);
  std::vector<char *> argv, envp;
  for (const std::string &a : args) argv.push_back(const_cast<char *>(a.c_str()));
  argv.push_back(nullptr);
  const std::vector<std::string> env = childEnv();
  for (const std::string &e : env) envp.push_back(const_cast<char *>(e.c_str()));
  envp.push_back(nullptr);
  posix_spawn_file_actions_t fa;
  posix_spawn_file_actions_init(&fa);
  auto give = [&](int fd, int as) {
    if (fd >= 0) posix_spawn_file_actions_adddup2(&fa, fd, as);
    else posix_spawn_file_actions_addopen(&fa, as, "/dev/null", O_RDWR, 0);
  };
  give(in, 0);
  give(out, 1);
  give(err, 2);
  pid_t pid = -1;
  const int bad = posix_spawnp(&pid, argv[0], &fa, nullptr, argv.data(), envp.data());
  posix_spawn_file_actions_destroy(&fa);
  return bad ? -1 : int(pid);
}

int ended(int pid, bool wait) {
  if (pv::loaded()) return pv::ended(pid, wait);
  int status = 1;
  for (;;) {
    const pid_t r = waitpid(pid, &status, wait ? 0 : WNOHANG);
    if (r == pid) return WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 1 : 2;
    if (r == 0) return 0;
    if (errno != EINTR) return 3; // the runner reaps children itself
  }
}
void stop(int pid) {
  if (!pv::loaded()) kill(pid, SIGTERM); // under PengVIn it isn't our child, and ends with its input or output
}

bool run(const std::vector<std::string> &args, std::string *said) {
  int p[2] = {-1, -1};
  if (said && pipe2(p, O_CLOEXEC) != 0) return false;
  const int pid = spawn(args, -1, p[1], -1);
  if (p[1] >= 0) close(p[1]);
  if (pid > 0 && said) {
    char b[1024];
    for (ssize_t n; (n = read(p[0], b, sizeof(b))) > 0 || (n < 0 && errno == EINTR);)
      if (n > 0) said->append(b, size_t(n));
  }
  if (p[0] >= 0) close(p[0]);
  if (pid <= 0) return false;
  const int how = ended(pid, true);
  return how == 1 || (how == 3 && (!said || !said->empty()));
}

} // namespace lnx

using lnx::posix;

// ---- Handles ------------------------------------------------------------------
namespace {
struct Object {
  virtual ~Object() = default;
};
struct Event : Object { // a thread's handle is one too, set when it ends
  std::mutex m;
  std::condition_variable cv;
  bool set = false, manual = false;
};
struct Shared : Object {
  std::shared_ptr<Event> e = std::make_shared<Event>();
};
struct File : Object {
  int fd = -1;
  ~File() override { if (fd >= 0) close(fd); }
};
struct Search : Object {
  DIR *dir = nullptr;
  std::string at, pattern;
  ~Search() override { if (dir) closedir(dir); }
};
template <class T> T *as(HANDLE h) {
  return h && h != INVALID_HANDLE_VALUE ? dynamic_cast<T *>(static_cast<Object *>(h)) : nullptr;
}
HANDLE give(Object *o) { return static_cast<HANDLE>(o); }
timespec clockNow(clockid_t c) {
  timespec t{};
  clock_gettime(c, &t);
  return t;
}
FILETIME fileTime(const timespec &t) {
  const uint64_t v = (uint64_t(t.tv_sec) + 11644473600ull) * 10000000ull + uint64_t(t.tv_nsec) / 100;
  return {DWORD(v), DWORD(v >> 32)};
}
template <class T> void fill(T &d, const struct stat &s) {
  d.dwFileAttributes = S_ISDIR(s.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
  d.ftLastWriteTime = fileTime(s.st_mtim);
  d.ftLastAccessTime = fileTime(s.st_atim);
  d.ftCreationTime = fileTime(s.st_ctim);
  d.nFileSizeHigh = DWORD(uint64_t(s.st_size) >> 32);
  d.nFileSizeLow = DWORD(s.st_size);
}
} // namespace

BOOL CloseHandle(HANDLE h) {
  if (!h || h == INVALID_HANDLE_VALUE) return FALSE;
  delete static_cast<Object *>(h);
  return TRUE;
}

// ---- Time and threads ------------------------------------------------------------
ULONGLONG GetTickCount64() {
  const timespec t = clockNow(CLOCK_MONOTONIC);
  return ULONGLONG(t.tv_sec) * 1000 + ULONGLONG(t.tv_nsec) / 1000000;
}
DWORD GetTickCount() { return DWORD(GetTickCount64()); }
BOOL QueryPerformanceFrequency(LARGE_INTEGER *f) { f->QuadPart = 1000000000; return TRUE; }
BOOL QueryPerformanceCounter(LARGE_INTEGER *c) {
  const timespec t = clockNow(CLOCK_MONOTONIC);
  c->QuadPart = LONGLONG(t.tv_sec) * 1000000000 + t.tv_nsec;
  return TRUE;
}
void GetLocalTime(SYSTEMTIME *o) {
  const timespec t = clockNow(CLOCK_REALTIME);
  tm l{};
  localtime_r(&t.tv_sec, &l);
  *o = {WORD(l.tm_year + 1900), WORD(l.tm_mon + 1), WORD(l.tm_wday), WORD(l.tm_mday), WORD(l.tm_hour), WORD(l.tm_min), WORD(l.tm_sec),
        WORD(t.tv_nsec / 1000000)};
}
void Sleep(DWORD ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

HANDLE CreateThread(void *, SIZE_T, LPTHREAD_START_ROUTINE fn, LPVOID arg, DWORD, DWORD *) {
  auto *h = new Shared;
  h->e->manual = true;
  std::thread([fn, arg, e = h->e] {
    const lnx::PlainNumbers plain;
    fn(arg);
    std::lock_guard<std::mutex> l(e->m);
    e->set = true;
    e->cv.notify_all();
  }).detach();
  return give(h);
}
HANDLE CreateEventW(void *, BOOL manual, BOOL set, LPCWSTR) {
  auto *h = new Shared;
  h->e->manual = manual != 0;
  h->e->set = set != 0;
  return give(h);
}
BOOL SetEvent(HANDLE h) {
  Shared *s = as<Shared>(h);
  if (!s) return FALSE;
  std::lock_guard<std::mutex> l(s->e->m);
  s->e->set = true;
  if (s->e->manual) s->e->cv.notify_all();
  else s->e->cv.notify_one();
  return TRUE;
}
BOOL ResetEvent(HANDLE h) {
  Shared *s = as<Shared>(h);
  if (!s) return FALSE;
  std::lock_guard<std::mutex> l(s->e->m);
  s->e->set = false;
  return TRUE;
}
DWORD WaitForSingleObject(HANDLE h, DWORD ms) {
  Shared *s = as<Shared>(h);
  if (!s) return DWORD(-1);
  std::shared_ptr<Event> e = s->e;
  std::unique_lock<std::mutex> l(e->m);
  if (ms == INFINITE) e->cv.wait(l, [&] { return e->set; });
  else if (!e->cv.wait_for(l, std::chrono::milliseconds(ms), [&] { return e->set; })) return WAIT_TIMEOUT;
  if (!e->manual) e->set = false;
  return WAIT_OBJECT_0;
}
DWORD GetCurrentProcessId() { return DWORD(getpid()); }
DWORD GetCurrentThreadId() { return DWORD(syscall(SYS_gettid)); }

BOOL ReadProcessMemory(HANDLE, const void *at, void *out, SIZE_T n, SIZE_T *got) {
  iovec to{out, n}, from{const_cast<void *>(at), n};
  const ssize_t r = process_vm_readv(getpid(), &to, 1, &from, 1, 0);
  if (got) *got = r > 0 ? SIZE_T(r) : 0;
  return r >= 0 && SIZE_T(r) == n;
}

// ---- Files ----------------------------------------------------------------------
static HANDLE openPosix(const std::string &p, DWORD access, DWORD how, DWORD flags) {
  int f = O_CLOEXEC;
  if (access & FILE_APPEND_DATA) f |= O_WRONLY | O_APPEND;
  else if (access & GENERIC_WRITE) f |= access & GENERIC_READ ? O_RDWR : O_WRONLY;
  if (how == CREATE_ALWAYS) f |= O_CREAT | O_TRUNC;
  else if (how == OPEN_ALWAYS) f |= O_CREAT;
  const int fd = open(p.c_str(), f, 0644);
  if (fd < 0) return INVALID_HANDLE_VALUE;
  if (flags & FILE_FLAG_DELETE_ON_CLOSE) unlink(p.c_str()); // gone from the folder now, from the disk when closed
  auto *o = new File;
  o->fd = fd;
  return give(o);
}
HANDLE CreateFileA(LPCSTR p, DWORD a, DWORD, void *, DWORD how, DWORD flags, HANDLE) { return openPosix(posix(p), a, how, flags); }
HANDLE CreateFileW(LPCWSTR p, DWORD a, DWORD, void *, DWORD how, DWORD flags, HANDLE) { return openPosix(posix(p), a, how, flags); }
BOOL ReadFile(HANDLE h, void *out, DWORD n, DWORD *got, void *) {
  File *f = as<File>(h);
  DWORD have = 0;
  while (f && have < n) {
    const ssize_t r = read(f->fd, static_cast<char *>(out) + have, n - have);
    if (r < 0 && errno == EINTR) continue;
    if (r < 0) { if (got) *got = have; return FALSE; }
    if (!r) break;
    have += DWORD(r);
  }
  if (got) *got = have;
  return f != nullptr;
}
BOOL WriteFile(HANDLE h, const void *p, DWORD n, DWORD *put, void *) {
  File *f = as<File>(h);
  DWORD done = 0;
  while (f && done < n) {
    const ssize_t r = write(f->fd, static_cast<const char *>(p) + done, n - done);
    if (r < 0 && errno == EINTR) continue;
    if (r <= 0) break;
    done += DWORD(r);
  }
  if (put) *put = done;
  return f && done == n;
}
BOOL SetFilePointerEx(HANDLE h, LARGE_INTEGER to, LARGE_INTEGER *at, DWORD from) {
  File *f = as<File>(h);
  const off_t r = f ? lseek(f->fd, to.QuadPart, from == FILE_BEGIN ? SEEK_SET : from == FILE_END ? SEEK_END : SEEK_CUR) : -1;
  if (r >= 0 && at) at->QuadPart = r;
  return r >= 0;
}
BOOL FlushFileBuffers(HANDLE h) {
  File *f = as<File>(h);
  return f && fdatasync(f->fd) == 0;
}
static DWORD attributes(const std::string &p) {
  struct stat s;
  if (stat(p.c_str(), &s) != 0) return INVALID_FILE_ATTRIBUTES;
  return S_ISDIR(s.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
}
DWORD GetFileAttributesA(LPCSTR p) { return attributes(posix(p)); }
DWORD GetFileAttributesW(LPCWSTR p) { return attributes(posix(p)); }
BOOL GetFileAttributesExA(LPCSTR p, GET_FILEEX_INFO_LEVELS, void *out) {
  struct stat s;
  if (stat(posix(p).c_str(), &s) != 0) return FALSE;
  fill(*static_cast<WIN32_FILE_ATTRIBUTE_DATA *>(out), s);
  return TRUE;
}
BOOL CreateDirectoryA(LPCSTR p, void *) { return mkdir(posix(p).c_str(), 0755) == 0; }
BOOL DeleteFileA(LPCSTR p) { return unlink(posix(p).c_str()) == 0; }
BOOL DeleteFileW(LPCWSTR p) { return unlink(posix(p).c_str()) == 0; }
BOOL MoveFileExA(LPCSTR a, LPCSTR b, DWORD flags) {
  const std::string from = posix(a), to = posix(b);
  if (flags & MOVEFILE_REPLACE_EXISTING) return rename(from.c_str(), to.c_str()) == 0;
  return renameat2(AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str(), RENAME_NOREPLACE) == 0 ||
         (errno == EINVAL && access(to.c_str(), F_OK) != 0 && rename(from.c_str(), to.c_str()) == 0); // a file system without it
}
BOOL CopyFileA(LPCSTR a, LPCSTR b, BOOL keep) {
  if (keep && access(posix(b).c_str(), F_OK) == 0) return FALSE;
  FILE *in = lnx::openFile(a, "rb"), *out = in ? lnx::openFile(b, "wb") : nullptr;
  bool ok = in && out;
  char buf[65536];
  for (size_t n; ok && (n = fread(buf, 1, sizeof(buf), in)) > 0;) ok = fwrite(buf, 1, n, out) == n;
  if (in) ok = !ferror(in) && ok, fclose(in);
  if (out) ok = fclose(out) == 0 && ok;
  return ok;
}
BOOL FindNextFileA(HANDLE h, WIN32_FIND_DATAA *out) {
  Search *s = as<Search>(h);
  if (!s) return FALSE;
  while (dirent *e = readdir(s->dir)) {
    if (fnmatch(s->pattern.c_str(), e->d_name, FNM_CASEFOLD) != 0 || strlen(e->d_name) >= sizeof(out->cFileName)) continue;
    struct stat st;
    if (stat((s->at + e->d_name).c_str(), &st) != 0) continue;
    fill(*out, st);
    strcpy(out->cFileName, e->d_name);
    return TRUE;
  }
  return FALSE;
}
HANDLE FindFirstFileA(LPCSTR pattern, WIN32_FIND_DATAA *out) {
  const std::string p = posix(pattern);
  const size_t slash = p.rfind('/');
  auto *s = new Search;
  s->at = slash == std::string::npos ? "./" : p.substr(0, slash + 1);
  // Only * and ? are special on Windows: a clip may have [ ] in its name.
  for (char c : slash == std::string::npos ? p : p.substr(slash + 1)) {
    if (c == '[' || c == ']') s->pattern += '\\';
    s->pattern += c;
  }
  if (s->pattern == "*.*") s->pattern = "*";
  s->dir = opendir(s->at.c_str());
  if (s->dir && FindNextFileA(give(s), out)) return give(s);
  delete s;
  return INVALID_HANDLE_VALUE;
}
BOOL FindClose(HANDLE h) { return CloseHandle(h); }

int SHFileOperationA(SHFILEOPSTRUCTA *op) {
  if (!op || op->wFunc != FO_DELETE) return 1;
  int bad = 0;
  for (const char *p = op->pFrom; p && *p; p += strlen(p) + 1) {
    const std::string f = posix(p);
    if (access(f.c_str(), F_OK) != 0) continue;
    // Only ever to the trash: a clip can't be made again.
    lnx::run({"gio", "trash", "--", f});
    if (access(f.c_str(), F_OK) == 0) bad = 1;
  }
  return bad;
}

// ---- Settings files ----------------------------------------------------------------
namespace {
std::mutex g_ini;
std::string trimmed(std::string s) {
  while (!s.empty() && isspace(uint8_t(s.back()))) s.pop_back();
  size_t i = 0;
  while (i < s.size() && isspace(uint8_t(s[i]))) ++i;
  return s.substr(i);
}
std::vector<std::string> linesOf(const char *file) {
  std::vector<std::string> out;
  FILE *f = lnx::openFile(file, "rb");
  if (!f) return out;
  std::string all;
  char b[4096];
  for (size_t n; (n = fread(b, 1, sizeof(b), f)) > 0;) all.append(b, n);
  fclose(f);
  if (all.compare(0, 3, "\xEF\xBB\xBF") == 0) all.erase(0, 3);
  for (size_t i = 0; i < all.size();) {
    size_t e = all.find('\n', i);
    if (e == std::string::npos) e = all.size();
    std::string l = all.substr(i, e - i);
    if (!l.empty() && l.back() == '\r') l.pop_back();
    out.push_back(std::move(l));
    i = e + 1;
  }
  return out;
}
bool isSection(const std::string &line, const char *name) {
  const std::string t = trimmed(line);
  const size_t e = t.find(']');
  return e != std::string::npos && strcasecmp(trimmed(t.substr(1, e - 1)).c_str(), name) == 0;
}
// The line with this key, or -1; end: where the section stops (-1: there is none).
int find(const std::vector<std::string> &l, const char *section, const char *key, int *end, std::string *value) {
  bool in = false;
  *end = -1;
  for (int i = 0; i < int(l.size()); ++i) {
    const std::string t = trimmed(l[size_t(i)]);
    if (!t.empty() && t[0] == '[') {
      if (in) return -1;
      in = isSection(t, section);
      if (in) *end = i + 1;
      continue;
    }
    if (!in || t.empty()) continue;
    *end = i + 1;
    if (t[0] == ';') continue;
    const size_t eq = t.find('=');
    if (eq == std::string::npos || strcasecmp(trimmed(t.substr(0, eq)).c_str(), key) != 0) continue;
    if (value) *value = trimmed(t.substr(eq + 1));
    return i;
  }
  return -1;
}
} // namespace

DWORD GetPrivateProfileStringA(LPCSTR section, LPCSTR key, LPCSTR def, char *out, DWORD size, LPCSTR file) {
  std::string v = def ? def : "";
  {
    std::lock_guard<std::mutex> l(g_ini);
    int end;
    std::string got;
    if (find(linesOf(file), section, key, &end, &got) >= 0) {
      if (got.size() >= 2 && (got[0] == '"' || got[0] == '\'') && got.back() == got[0]) got = got.substr(1, got.size() - 2);
      v = got;
    }
  }
  if (!size) return 0;
  const size_t n = std::min(v.size(), size_t(size) - 1);
  memcpy(out, v.data(), n);
  out[n] = 0;
  return DWORD(n);
}
UINT GetPrivateProfileIntA(LPCSTR section, LPCSTR key, int def, LPCSTR file) {
  char b[64];
  if (!GetPrivateProfileStringA(section, key, "", b, sizeof(b), file)) return UINT(def);
  return UINT(strtol(b, nullptr, 0));
}
BOOL WritePrivateProfileStringA(LPCSTR section, LPCSTR key, LPCSTR value, LPCSTR file) {
  std::lock_guard<std::mutex> lock(g_ini);
  std::vector<std::string> l = linesOf(file);
  int end;
  const int at = find(l, section, key, &end, nullptr);
  const std::string line = std::string(key) + "=" + (value ? value : "");
  if (at >= 0) {
    if (value) l[size_t(at)] = line;
    else l.erase(l.begin() + at);
  } else if (value) {
    if (end < 0) {
      l.push_back("[" + std::string(section) + "]");
      end = int(l.size());
    }
    l.insert(l.begin() + end, line);
  }
  const std::string part = std::string(file) + ".tmp";
  FILE *f = lnx::openFile(part.c_str(), "wb");
  if (!f) return FALSE;
  for (const std::string &s : l) fprintf(f, "%s\r\n", s.c_str());
  const bool ok = !ferror(f);
  return (fclose(f) == 0 && ok) && MoveFileExA(part.c_str(), file, MOVEFILE_REPLACE_EXISTING);
}

// ---- Text (wchar_t is a whole character here) ------------------------------------------
int MultiByteToWideChar(UINT, DWORD flags, LPCSTR s, int n, wchar_t *out, int size) {
  const size_t len = n < 0 ? strlen(s) + 1 : size_t(n);
  int o = 0;
  for (size_t i = 0; i < len;) {
    const uint8_t c = uint8_t(s[i]);
    int more = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : -1;
    uint32_t v = more <= 0 ? c : c & (0x3F >> more);
    if (more < 0 || i + size_t(more) >= len + (more == 0)) more = 0, v = c < 0x80 ? c : 0xFFFD;
    for (int k = 1; k <= more; ++k) {
      if ((uint8_t(s[i + size_t(k)]) & 0xC0) != 0x80) { v = 0xFFFD; more = k - 1; break; }
      v = v << 6 | (uint8_t(s[i + size_t(k)]) & 0x3F);
    }
    if (v == 0xFFFD && (flags & MB_ERR_INVALID_CHARS) && !(c == 0xEF && more == 2)) return 0;
    i += size_t(more) + 1;
    if (size) {
      if (o >= size) return 0;
      out[o] = wchar_t(v);
    }
    ++o;
  }
  return o;
}
int WideCharToMultiByte(UINT, DWORD, LPCWSTR s, int n, char *out, int size, LPCSTR, BOOL *) {
  const size_t len = n < 0 ? wcslen(s) + 1 : size_t(n);
  int o = 0;
  for (size_t i = 0; i < len; ++i) {
    const uint32_t c = uint32_t(s[i]);
    char b[4];
    int k = 1;
    if (c < 0x80) b[0] = char(c);
    else if (c < 0x800) b[0] = char(0xC0 | c >> 6), b[1] = char(0x80 | (c & 63)), k = 2;
    else if (c < 0x10000) b[0] = char(0xE0 | c >> 12), b[1] = char(0x80 | (c >> 6 & 63)), b[2] = char(0x80 | (c & 63)), k = 3;
    else b[0] = char(0xF0 | (c >> 18 & 7)), b[1] = char(0x80 | (c >> 12 & 63)), b[2] = char(0x80 | (c >> 6 & 63)), b[3] = char(0x80 | (c & 63)), k = 4;
    if (size) {
      if (o + k > size) return 0;
      memcpy(out + o, b, size_t(k));
    }
    o += k;
  }
  return o;
}
int LCIDToLocaleName(DWORD, wchar_t *out, int size, DWORD) {
  std::string v;
  for (const char *n : {"LC_ALL", "LC_MESSAGES", "LANG"})
    if (const char *e = v.empty() ? getenv(n) : nullptr) v = e;
  v = v.substr(0, v.find_first_of(".@"));
  if (v.empty() || v == "C" || v == "POSIX") v = "en-US";
  for (char &c : v)
    if (c == '_') c = '-';
  return MultiByteToWideChar(CP_UTF8, 0, v.c_str(), -1, out, size);
}
int LCMapStringEx(LPCWSTR name, DWORD, LPCWSTR s, int n, wchar_t *out, int size, void *, void *, LPARAM) {
  static const locale_t utf8 = newlocale(LC_CTYPE_MASK, "C.UTF-8", nullptr);
  const bool turkish = name && (name[0] == L't' || name[0] == L'a') && (name[1] == L'r' || name[1] == L'z');
  int o = 0;
  for (int i = 0; i < n && o + 1 < size; ++i) {
    if (s[i] == 0xDF) out[o++] = L'S', out[o++] = L'S';
    else if (turkish && s[i] == L'i') out[o++] = 0x130;
    else out[o++] = wchar_t(utf8 ? towupper_l(wint_t(s[i]), utf8) : towupper(wint_t(s[i])));
  }
  return o;
}
void OutputDebugStringA(LPCSTR s) { fprintf(stderr, "%s\n", s); }

// ---- This plugin's file -------------------------------------------------------------------
BOOL GetModuleHandleExA(DWORD, LPCSTR address, HMODULE *out) {
  Dl_info i{};
  *out = dladdr(address, &i) ? i.dli_fbase : nullptr;
  return *out != nullptr;
}
DWORD GetModuleFileNameA(HMODULE m, char *out, DWORD size) {
  Dl_info i{};
  if (!size) return 0;
  out[0] = 0;
  if (!dladdr(m, &i) || !i.dli_fname) return 0;
  char full[PATH_MAX];
  std::string p = realpath(i.dli_fname, full) ? full : i.dli_fname;
  if (lnx::pv::loaded()) p = lnx::pv::dataDir() + "/ViceEditor.so"; // it loads a copy, and has a folder for what we make
  for (char &c : p)
    if (c == '/') c = '\\';
  snprintf(out, size, "%s", p.c_str());
  return DWORD(strlen(out));
}

int GetKeyNameTextA(LONG code, char *out, int size) {
  static const struct { int vk; const char *name; } k[] = {{VK_OEM_1, ";"}, {VK_OEM_PLUS, "="}, {VK_OEM_COMMA, ","}, {VK_OEM_MINUS, "-"},
      {VK_OEM_PERIOD, "."}, {VK_OEM_2, "/"}, {VK_OEM_3, "`"}, {VK_OEM_4, "["}, {VK_OEM_5, "\\"}, {VK_OEM_6, "]"}, {VK_OEM_7, "'"}};
  for (const auto &e : k)
    if (e.vk == code >> 16) return snprintf(out, size_t(size), "%s", e.name);
  return 0;
}
