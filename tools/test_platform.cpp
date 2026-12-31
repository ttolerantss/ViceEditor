// Tests of what src/linux does for the shared code: fault guards, detours, files,
// settings, text, ffmpeg, pictures, and the grab of the game's window. Linked with
// the plugin's own objects, but for the exporter, which is included whole.
// tools/test.sh builds and runs it, on an X server of its own.
#include "../src/ve/exporter.cpp"
#include "../src/gameabi.h"
#include "../src/seh.h"
#include "../src/ve/thumbs.h"
#include "main.h"
#include "stb_image.h"

#include "../src/linux/fiber.h"
#include <asm/prctl.h>
#include <clocale>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <thread>
#include <xcb/xcb.h>

static int g_bad = 0;
#define CHECK(x) do { const bool ok_ = (x); printf("%s  %s\n", ok_ ? "ok  " : "FAIL", #x); g_bad += !ok_; } while (0)

// ---- Faults
static int readAt(const volatile int *p) {
  VE_TRY { return *p; }
  VE_EXCEPT(1) { return -1; }
}
static int nested() {
  VE_TRY {
    if (readAt(nullptr) != -1) return 1;
    *reinterpret_cast<volatile int *>(8) = 1; // the outer guard's
    return 2;
  }
  VE_EXCEPT(1) { return readAt(nullptr) == -1 ? 0 : 3; }
}
GAME_ABI static int faulty(int *p) { return *p + 1; }
static int throughGame(int *p) {
  VE_TRY { return reinterpret_cast<int(GAME_ABI *)(int *)>(&faulty)(p); }
  VE_EXCEPT(1) { return -1; }
}
static sigjmp_buf g_other;
static int g_forwarded = 0;

// ---- Detours
using JobFn = uint64_t(GAME_ABI *)(uint8_t *);
static JobFn g_job;
static bool(GAME_ABI *g_photo)(int);
GAME_ABI static uint64_t jobDetour(uint8_t *j) { return g_job(j) + 1; }
GAME_ABI static bool photoDetour(int s) { return s == 7 || g_photo(s); }

// ---- The script's stack, as the game's functions with large frames see it
static const uint8_t kChkstk[] = { // the game's own, at 0x5647140
    0x48, 0x83, 0xec, 0x10, 0x4c, 0x89, 0x14, 0x24, 0x4c, 0x89, 0x5c, 0x24, 0x08, 0x4d, 0x33, 0xdb, 0x4c, 0x8d, 0x54, 0x24,
    0x18, 0x4c, 0x2b, 0xd0, 0x4d, 0x0f, 0x42, 0xd3, 0x65, 0x4c, 0x8b, 0x1c, 0x25, 0x10, 0x00, 0x00, 0x00, 0x4d, 0x3b, 0xd3,
    0x73, 0x16, 0x66, 0x41, 0x81, 0xe2, 0x00, 0xf0, 0x4d, 0x8d, 0x9b, 0x00, 0xf0, 0xff, 0xff, 0x41, 0xc6, 0x03, 0x00, 0x4d,
    0x3b, 0xd3, 0x75, 0xf0, 0x4c, 0x8b, 0x14, 0x24, 0x4c, 0x8b, 0x5c, 0x24, 0x08, 0x48, 0x83, 0xc4, 0x10, 0xc3};
static void *g_probe, *g_threadFiber, *g_script;
static int g_ran = 0;
static bool g_within = true;
__attribute__((noinline)) static void largeFrame() {
  uint64_t size = 0x5000;
  __asm__ volatile("sub $128, %%rsp\ncall *%1\nadd $128, %%rsp" : "+a"(size) : "r"(g_probe) : "r10", "r11", "memory", "cc");
}
static void scriptLoop(void *) {
  for (;;) {
    uintptr_t low, high, sp;
    __asm__ volatile("mov %%gs:0x10, %0\nmov %%gs:8, %1\nmov %%rsp, %2" : "=r"(low), "=r"(high), "=r"(sp));
    g_within = g_within && low < sp && sp < high;
    largeFrame();
    ++g_ran;
    SwitchToFiber(g_threadFiber);
  }
}
static bool tickOnItsOwnThread() { // the limits are kept, and nothing below them is written
  bool ok = false;
  std::thread([&] {
    constexpr size_t kBelow = 64u << 10;
    auto *m = static_cast<uint8_t *>(mmap(nullptr, 2 * kBelow, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
    memset(m, 0xAA, kBelow);
    uintptr_t teb[16] = {}; // its thread's stack is said to start above what must stay as it is
    teb[1] = uintptr_t(m) + 2 * kBelow;
    teb[2] = uintptr_t(m) + kBelow;
    teb[6] = uintptr_t(teb);
    const uintptr_t high = teb[1], low = teb[2];
    syscall(SYS_arch_prctl, ARCH_SET_GS, teb);
    g_threadFiber = ConvertThreadToFiber(nullptr);
    if (!g_script) g_script = CreateFiber(0, scriptLoop, nullptr);
    SwitchToFiber(g_script);
    ConvertFiberToThread();
    ok = teb[1] == high && teb[2] == low;
    for (size_t i = 0; i < kBelow; ++i) ok = ok && m[i] == 0xAA;
    syscall(SYS_arch_prctl, ARCH_SET_GS, 0);
    munmap(m, 2 * kBelow);
  }).join();
  return ok;
}

int main() {
  setvbuf(stdout, nullptr, _IONBF, 0);
  // Someone else's handler was there first.
  struct sigaction sa {};
  sa.sa_handler = [](int) { ++g_forwarded; siglongjmp(g_other, 1); };
  sa.sa_flags = SA_NODEFER;
  sigaction(SIGSEGV, &sa, nullptr);
  lnx::installSehHandler();
  int seven = 7;
  CHECK(readAt(&seven) == 7);
  bool all = true;
  for (int i = 0; i < 1000; ++i) all = all && readAt(nullptr) == -1;
  CHECK(all);
  CHECK(nested() == 0);
  CHECK(throughGame(&seven) == 8 && throughGame(nullptr) == -1);
  if (sigsetjmp(g_other, 0) == 0) *reinterpret_cast<volatile int *>(16) = 1;
  CHECK(g_forwarded == 1);
  g_probe = mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  memcpy(g_probe, kChkstk, sizeof(kChkstk));
  mprotect(g_probe, 4096, PROT_READ | PROT_EXEC);
  const bool tick1 = tickOnItsOwnThread(), tick2 = tickOnItsOwnThread(); // the script moves to another thread
  CHECK(tick1 && tick2 && g_ran == 2 && g_within);

  // A stand-in for the game's image, found by its header.
  constexpr size_t kSize = 184995840;
  uint8_t *img = static_cast<uint8_t *>(mmap(nullptr, kSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0));
  const uint32_t pe = 0x80, stamp = 1794606036u, size = kSize;
  memcpy(img, "MZ", 2);
  memcpy(img + 0x3C, &pe, 4);
  memcpy(img + pe, "PE\0\0", 4);
  memcpy(img + pe + 8, &stamp, 4);
  memcpy(img + pe + 24 + 56, &size, 4);
  constexpr uint32_t kJob = 0x048AB3F0, kPhoto = 0x04EEC1E0; // where the game has them, with its first bytes
  const uint8_t job[] = {0x41, 0x57, 0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x30, 0x48, 0x8B, 0x41, 0x40, 0x48, 0x01, 0xC0,
                         0x48, 0x83, 0xC4, 0x30, 0x5B, 0x5F, 0x5E, 0x41, 0x5E, 0x41, 0x5F, 0xC3}; // twice what is at +0x40
  const uint8_t photo[] = {0x83, 0xF9, 0x02, 0x0F, 0x94, 0xC0, 0xC3, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC};
  memcpy(img + kJob, job, sizeof(job));
  memcpy(img + kPhoto, photo, sizeof(photo));
  for (uint32_t at : {kJob, kPhoto}) mprotect(img + (at & ~0xFFFu), 0x1000, PROT_READ | PROT_EXEC);
  CHECK(getGameBase() == img && getGameVersion() == stamp);
  uint8_t data[0x48] = {};
  const uint64_t twenty = 20;
  memcpy(data + 0x40, &twenty, 8);
  auto callJob = reinterpret_cast<JobFn>(img + kJob);
  auto callPhoto = reinterpret_cast<bool(GAME_ABI *)(int)>(img + kPhoto);
  CHECK(callJob(data) == 40 && callPhoto(2) && !callPhoto(7));
  static vise_host_api_v1 host{};
  vise_handle_t h{};
  vise_hook_desc_v1 d{};
  d.size = sizeof(d);
  d.target_rva = kJob;
  d.detour = reinterpret_cast<void *>(&jobDetour);
  d.original = reinterpret_cast<void **>(&g_job);
  d.expected = job;
  d.expected_len = 16;
  CHECK(placeHook(&host, &d, &h) == VISE_OK && callJob(data) == 41 && g_job(data) == 40);
  CHECK(placeHook(&host, &d, &h) == VISE_ERR_NOT_FOUND); // already changed: left alone
  d.target_rva = kPhoto;
  d.detour = reinterpret_cast<void *>(&photoDetour);
  d.original = reinterpret_cast<void **>(&g_photo);
  d.expected = photo;
  CHECK(placeHook(&host, &d, &h) == VISE_OK && callPhoto(2) && callPhoto(7) && !callPhoto(3));
  CHECK(readAt(reinterpret_cast<int *>(img + kPhoto)) != -1);
  FILE *maps = fopen("/proc/self/maps", "r");
  char line[4600];
  bool wx = false;
  while (fgets(line, sizeof(line), maps)) wx = wx || strstr(line, "rwxp");
  fclose(maps);
  CHECK(!wx); // put back as it was

  // ---- Files and settings
  const std::string dir = ve::paths::sub("Temp");
  CHECK(dir.find('\\') != std::string::npos && ve::paths::exists(dir));
  const std::string ini = dir + "\\a [b].ini";
  FILE *f = fopen(ini.c_str(), "wb");
  fputs("; hello\r\n[Other]\r\nx=1\r\n[Main]\r\nA = one \r\n; note\r\nb=\"q\"\r\n\r\n[Last]\r\na=no\r\n", f);
  fclose(f);
  char v[64];
  auto get = [&](const char *s, const char *k) { GetPrivateProfileStringA(s, k, "-", v, sizeof(v), ini.c_str()); return std::string(v); };
  CHECK(get("main", "a") == "one" && get("Main", "b") == "q" && get("Main", "x") == "-");
  WritePrivateProfileStringA("Main", "a", "two", ini.c_str());
  WritePrivateProfileStringA("Main", "new", "3", ini.c_str());
  WritePrivateProfileStringA("Fresh", "k", "4", ini.c_str());
  CHECK(get("Main", "a") == "two" && get("Main", "new") == "3" && get("Fresh", "k") == "4" && get("Last", "a") == "no" && get("Last", "new") == "-");
  WIN32_FIND_DATAA fd;
  HANDLE s = FindFirstFileA((dir + "\\A [B]*.INI").c_str(), &fd);
  CHECK(s != INVALID_HANDLE_VALUE && !strcmp(fd.cFileName, "a [b].ini") && !FindNextFileA(s, &fd));
  FindClose(s);
  CHECK(MoveFileExA(ini.c_str(), (dir + "\\c.ini").c_str(), 0) && !ve::paths::exists(ini));
  CopyFileA((dir + "\\c.ini").c_str(), ini.c_str(), TRUE);
  CHECK(!MoveFileExA(ini.c_str(), (dir + "\\c.ini").c_str(), 0) && ve::paths::exists(ini)); // never over another
  DeleteFileA(ini.c_str());
  DeleteFileA((dir + "\\c.ini").c_str());
  CHECK(MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, "\xC3\x28", 2, nullptr, 0) == 0);
  CHECK(MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, "\xC3", 1, nullptr, 0) == 0);
  wchar_t w[8] = L"";
  CHECK(MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, "\xC3\xA8\xE2\x82\xAC\xF0\x9F\x98\x80", -1, w, 8) == 4 && w[0] == 0xE8 && w[1] == 0x20AC && w[2] == 0x1F600);
  if (setlocale(LC_ALL, "it_IT.UTF-8") || setlocale(LC_ALL, "de_DE.UTF-8")) {
    snprintf(v, sizeof(v), "%.1f", 1.5);
    const std::string there = v;
    const lnx::PlainNumbers plain;
    snprintf(v, sizeof(v), "%.1f", 1.5);
    CHECK(there == "1,5" && !strcmp(v, "1.5"));
  } else puts("skip  number formats: no it_IT or de_DE here");
  setlocale(LC_ALL, "C");

  // ---- Pictures and ffmpeg
  using namespace ve::exporter;
  const uint32_t W = 320, H = 180;
  std::vector<uint8_t> px(size_t(W) * H * 4, 255);
  for (size_t i = 0; i < px.size(); i += 4) px[i] = 200, px[i + 1] = 100, px[i + 2] = 50;
  auto is = [](const uint8_t *p, int r, int g, int b) { return abs(p[0] - r) < 6 && abs(p[1] - g) < 6 && abs(p[2] - b) < 6; };
  auto reads = [&](const std::string &file) {
    int a = 0, b = 0, n = 0;
    uint8_t *p = stbi_load(lnx::posix(file.c_str()).c_str(), &a, &b, &n, 4);
    const bool ok = p && a == int(W) && b == int(H) && is(p, 200, 100, 50);
    stbi_image_free(p);
    return ok;
  };
  CHECK(writePng(dir + "\\p.png", px.data(), W, H) && reads(dir + "\\p.png"));
  uint32_t ow = 0, oh = 0;
  const std::vector<uint8_t> small = ve::thumbs::shrink(px.data(), W, H, ow, oh);
  CHECK(ve::thumbs::writeJpeg(dir + "\\p.jpg", small, ow, oh) && ow == W && oh == H && reads(dir + "\\p.jpg"));
  if (ffmpegFound()) {
    for (Format fmt : {Format::Mp4H264, Format::Gif, Format::WebM}) {
      Options o;
      o.format = fmt;
      const std::string out = lnx::posix((dir + "\\my clip." + formatExt(fmt)).c_str());
      Encoder e;
      bool ok = e.open(ffmpegPath(), ffmpegArgs(o, W, H, out, ""));
      for (int i = 0; ok && i < 15; ++i) ok = e.write(px.data(), px.size());
      ok = e.finish(ok) && ok;
      std::string said;
      lnx::run({"ffprobe", "-v", "error", "-count_frames", "-show_entries", "stream=nb_read_frames,width", "-of", "csv=p=0", out}, &said);
      printf("      %s: %s", formatName(fmt), said.empty() ? "nothing\n" : said.c_str());
      CHECK(ok && said.find("320,15") == 0);
    }
    Encoder e; // ffmpeg gone: an error, not a signal that ends the game
    CHECK(e.open(ffmpegPath(), "-nonsense"));
    bool wrote = true;
    for (int i = 0; wrote && i < 200; ++i) wrote = e.write(px.data(), px.size()), Sleep(5);
    CHECK(!wrote && !e.finish(true));
  } else puts("skip  ffmpeg: not here");

  // ---- The window: found, and grabbed without what lies over it
  xcb_connection_t *c = xcb_connect(nullptr, nullptr);
  const xcb_window_t root = xcb_setup_roots_iterator(xcb_get_setup(c)).data->root, win = xcb_generate_id(c);
  xcb_create_window(c, XCB_COPY_FROM_PARENT, win, root, 10, 20, 640, 360, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT, XCB_COPY_FROM_PARENT, 0, nullptr);
  auto *a = xcb_intern_atom_reply(c, xcb_intern_atom(c, 0, 11, "_NET_WM_PID"), nullptr);
  const uint32_t pid = uint32_t(getpid());
  xcb_change_property(c, XCB_PROP_MODE_REPLACE, win, a->atom, XCB_ATOM_CARDINAL, 32, 1, &pid);
  xcb_map_window(c, win);
  xcb_flush(c);
  Sleep(100);
  xcb_set_input_focus(c, XCB_INPUT_FOCUS_PARENT, win, XCB_CURRENT_TIME);
  xcb_flush(c);
  lnx::startX11();
  for (int i = 0; i < 100 && !lnx::gameWindow().front; ++i) Sleep(20);
  const lnx::GameWindow g = lnx::gameWindow();
  CHECK(g.id == win && g.x == 10 && g.y == 20 && g.w == 640 && g.h == 360 && g.front);
  xcb_gcontext_t gc = xcb_generate_id(c);
  xcb_create_gc(c, gc, win, 0, nullptr);
  auto paint = [&](uint32_t colour) {
    xcb_change_gc(c, gc, XCB_GC_FOREGROUND, &colour);
    const xcb_rectangle_t r{0, 0, 640, 360};
    xcb_poly_fill_rectangle(c, win, gc, 1, &r);
    xcb_flush(c);
  };
  lnx::Overlay over;
  CHECK(over.ok());
  std::vector<uint8_t> white(size_t(g.w) * size_t(g.h) * 4, 255);
  over.show(g, white.data(), g.w, g.h);
  CHECK(ve::capture::install());
  for (int i = 0; i < 100 && !ve::capture::ready(); ++i) paint(0x102030 + (i & 1)), Sleep(10);
  CHECK(ve::capture::ready());
  ve::capture::request();
  for (int i = 0; i < 100 && !ve::capture::done(); ++i) paint(i > 20 ? 0 : 0xC86432), Sleep(10);
  CHECK(ve::capture::ok() && ve::capture::width() == 640 && ve::capture::height() == 360);
  if (ve::capture::ok()) CHECK(is(ve::capture::pixels().data() + (640 * 100 + 50) * 4, 0xC8, 0x64, 0x32)); // the game's, not white
  over.hide();
  ve::capture::request();
  Sleep(200); // the game draws nothing
  CHECK(!ve::capture::done());
  ve::capture::cancel();
  printf("%s\n", g_bad ? "FAIL" : "PASS");
  _exit(g_bad ? 1 : 0); // the plugin's threads never end
}
