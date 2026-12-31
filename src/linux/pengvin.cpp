// ViceEditor on Linux - as a PengVIn mod (pengvin.h). PengVIn calls pengvin_mod_entry;
// we hand VISE's own entry points to its VISE mod over the event bus, as PengVIn's
// vise-bridge does, and VISE starts us from there like any of its plugins.
#include "pengvin.h"
#include "platform.h"
#include "vise.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <poll.h>
#include <fcntl.h>
#include <thread>
#include <unistd.h>

extern "C" vise_status_t VISE_CALL vise_plugin_init(const vise_host_api_v1 *, vise_plugin_info_v1 *);
extern "C" void VISE_CALL vise_plugin_shutdown(const vise_host_api_v1 *);

namespace lnx::pv {
namespace {
std::atomic<const pengvin_host_api_t *> g_host{nullptr};
std::atomic<bool> g_loaded{false};
std::string g_data, g_register;
uint64_t g_ready = 0;

pengvin_utf8_t view(const std::string &s) { return {reinterpret_cast<const uint8_t *>(s.data()), s.size()}; }
std::string text(pengvin_utf8_t v) { return v.data ? std::string(reinterpret_cast<const char *>(v.data), v.len) : std::string(); }
std::string json(const std::string &s) {
  std::string o = "\"";
  for (char c : s) {
    char b[8];
    if (c == '"' || c == '\\') o += '\\', o += c;
    else if (uint8_t(c) < 32) snprintf(b, sizeof(b), "\\u%04x", unsigned(uint8_t(c))), o += b;
    else o += c;
  }
  return o + "\"";
}
void registerWithVise() {
  if (const pengvin_host_api_t *h = host()) h->events.emit(h->events.ctx, PENGVIN_UTF8_LIT("vise:register_plugin"), view(g_register), PENGVIN_EVENT_EXCLUDE_SELF);
}

// ---- The picture ---------------------------------------------------------------------
std::mutex g_lock;
std::vector<uint8_t> g_rgba; // straight alpha, as canvases want it
int g_w = 0, g_h = 0;
uint64_t g_made = 0;
bool g_shown = false;

void overlay(uintptr_t, const pengvin_overlay_t *s) {
  static uint32_t s_canvas = 0;
  static int s_w = 0, s_h = 0;
  static uint64_t s_has = 0;
  onSize(int(s->width), int(s->height));
  std::unique_lock<std::mutex> l(g_lock);
  if (!g_shown || g_rgba.empty()) return;
  if (!s_canvas || s_w != g_w || s_h != g_h) {
    if (s_canvas) s->canvas_destroy(s->ctx, s_canvas);
    s_canvas = s->canvas_create(s->ctx, uint32_t(g_w), uint32_t(g_h));
    s_w = g_w;
    s_h = g_h;
    s_has = 0;
    if (!s_canvas) return;
  }
  if (s_has != g_made && s->canvas_update(s->ctx, s_canvas, g_rgba.data(), g_rgba.size(), uint32_t(g_w) * 4)) s_has = g_made;
  l.unlock();
  if (s_has) s->canvas_draw(s->ctx, s_canvas, 0, 0, s->width, s->height, 1, 1, 1, 1);
}

// ---- Callbacks -------------------------------------------------------------------------
void tick(uintptr_t, uint32_t, double, bool) { onTick(); }
bool key(uintptr_t, uint8_t vk, bool down, uint16_t repeats, uint8_t) {
  onKey(vk, down, repeats > 0);
  return false; // what the game isn't to have is kept from it in onTick
}
bool mouse(uintptr_t, uint8_t buttons, int32_t dx, int32_t dy, int32_t wheel) {
  onMouse(buttons, dx, dy, wheel);
  return mouseTaken();
}
uint32_t gamepad(uintptr_t, uint32_t slot, bool connected, pengvin_pad_t *pad) { return onPad(slot, connected, pad); }
void shutdown(uintptr_t) { // VISE has stopped us already, or never started us
  const pengvin_host_api_t *h = g_host.exchange(nullptr);
  if (h && g_ready) h->events.unsubscribe(h->events.ctx, g_ready);
  usleep(50000); // a thread of ours may be in a call
}

// ---- Programs -----------------------------------------------------------------------------
std::mutex g_progLock;
std::condition_variable g_progEnd;
std::map<int, int> g_progs; // id -> as ended() says

void feed(int &from, int &to) { // what there is, on to where it goes; -1 there: nowhere
  char b[65536];
  const ssize_t n = read(from, b, sizeof(b));
  if (n < 0 && (errno == EINTR || errno == EAGAIN)) return;
  bool stop = n <= 0;
  for (ssize_t at = 0; to >= 0 && at < n;) {
    const ssize_t put = write(to, b + at, size_t(n - at));
    if (put < 0 && errno == EINTR) continue;
    if (put <= 0) { stop = true; break; } // nobody reads it any more: the program is told the same way
    at += put;
  }
  if (!stop) return;
  close(from);
  if (to >= 0) close(to);
  from = to = -1;
}
void watch(int id, int said, int errors, int code, int out, int err) {
  sigset_t pipe;
  sigemptyset(&pipe);
  sigaddset(&pipe, SIGPIPE);
  pthread_sigmask(SIG_BLOCK, &pipe, nullptr);
  char status[16] = "";
  size_t have = 0;
  while (said >= 0 || errors >= 0 || code >= 0) {
    pollfd p[3] = {{said, POLLIN, 0}, {errors, POLLIN, 0}, {code, POLLIN, 0}};
    if (poll(p, 3, -1) < 0 && errno != EINTR) break;
    if (p[0].revents) feed(said, out);
    if (p[1].revents) feed(errors, err);
    if (p[2].revents) {
      const ssize_t n = read(code, status + have, sizeof(status) - 1 - have);
      if (n > 0) have += size_t(n);
      else if (n == 0 || errno != EINTR) close(code), code = -1;
    }
  }
  std::lock_guard<std::mutex> l(g_progLock);
  g_progs[id] = have && status[0] == '0' ? 1 : 2;
  g_progEnd.notify_all();
}

} // namespace

const pengvin_host_api_t *host() { return g_host.load(std::memory_order_acquire); }
bool loaded() { return g_loaded.load(std::memory_order_acquire); }
std::string dataDir() { return g_data; }

int spawn(const std::vector<std::string> &args, int in, int out, int err) {
  const pengvin_host_api_t *h = host();
  if (!h || args.empty()) return -1;
  // Its helper is the program's parent, not we: the shell tells us how it ended.
  std::vector<const char *> argv{"sh", "-c", "\"$@\" 3>&-; echo $? >&3", "sh"};
  for (const std::string &a : args) argv.push_back(a.c_str());
  pengvin_program_run_t run{};
  run.size = sizeof(run);
  run.argc = uint32_t(argv.size());
  run.argv = argv.data();
  run.input = in;
  run.extra = 1;
  pengvin_program_started_t got{};
  got.size = sizeof(got);
  if (const int bad = h->programs.run(h->programs.ctx, &run, &got)) {
    const std::string say = "a program couldn't be started (" + args[0] + "): " + strerror(bad);
    h->log(h->ctx, PENGVIN_LOG_WARN, view(say));
    return -1;
  }
  static std::atomic<int> s_id{0};
  const int id = ++s_id;
  {
    std::lock_guard<std::mutex> l(g_progLock);
    g_progs[id] = 0;
  }
  auto ours = [](int fd) { return fd >= 0 ? fcntl(fd, F_DUPFD_CLOEXEC, 0) : -1; };
  std::thread(watch, id, got.output, got.errors, got.extra[0], ours(out), ours(err)).detach();
  return id;
}
int ended(int id, bool wait) {
  std::unique_lock<std::mutex> l(g_progLock);
  if (wait) g_progEnd.wait(l, [&] { return !g_progs.count(id) || g_progs[id]; });
  const auto it = g_progs.find(id);
  if (it == g_progs.end()) return 2;
  const int how = it->second;
  if (how) g_progs.erase(it);
  return how;
}

void show(const uint8_t *bgra, int w, int h) {
  static std::vector<uint8_t> s_next; // the UI thread's
  s_next.resize(size_t(w) * size_t(h) * 4);
  const uint8_t *s = bgra;
  uint8_t *d = s_next.data();
  for (size_t i = 0, n = size_t(w) * size_t(h); i < n; ++i, s += 4, d += 4) {
    const unsigned a = s[3];
    if (a == 255) d[0] = s[2], d[1] = s[1], d[2] = s[0];
    else if (!a) d[0] = d[1] = d[2] = 0;
    else
      for (int k = 0; k < 3; ++k) d[k] = uint8_t(std::min(255u, (s[2 - k] * 255u + a / 2) / a));
    d[3] = uint8_t(a);
  }
  std::lock_guard<std::mutex> l(g_lock);
  g_rgba.swap(s_next);
  g_w = w;
  g_h = h;
  ++g_made;
  g_shown = true;
}
void hide() {
  std::lock_guard<std::mutex> l(g_lock);
  g_shown = false;
}

} // namespace lnx::pv

extern "C" __attribute__((visibility("default"))) bool pengvin_mod_entry(const pengvin_host_api_t *h, pengvin_mod_callbacks_t *cb) {
  using namespace lnx::pv;
  // Everything used is in 1.6, whose last field comes before phone.
  if (!h || !cb || h->abi_version != PENGVIN_MOD_ABI_VERSION || h->size < offsetof(pengvin_host_api_t, phone) || cb->size < sizeof(*cb)) return false;
  g_data = text(h->data_dir);
  if (g_data.empty()) return false;
  g_host.store(h, std::memory_order_release);
  g_loaded.store(true, std::memory_order_release);
  cb->tick = tick;
  cb->overlay = overlay;
  cb->on_key = key;
  cb->on_mouse = mouse;
  cb->on_gamepad = gamepad;
  cb->shutdown = ::lnx::pv::shutdown;
  char at[96];
  snprintf(at, sizeof(at), ",\"init\":\"0x%zx\",\"shutdown\":\"0x%zx\"}", reinterpret_cast<size_t>(&vise_plugin_init),
           reinterpret_cast<size_t>(&vise_plugin_shutdown));
  g_register = "{\"name\":\"ViceEditor\",\"dir\":" + json(text(h->mod_dir)) + at;
  g_ready = h->events.subscribe(h->events.ctx, PENGVIN_UTF8_LIT("vise:ready"), [](uintptr_t, pengvin_utf8_t, pengvin_utf8_t) { registerWithVise(); }, 0);
  registerWithVise();
  h->log(h->ctx, PENGVIN_LOG_INFO, PENGVIN_UTF8_LIT("Vice Editor: handed to VISE; the VISE mod has to be on"));
  return true;
}
