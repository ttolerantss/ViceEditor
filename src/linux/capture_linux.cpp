// ViceEditor on Linux - grabbing the game's finished frames (ve/capture.h): from
// the X server, which keeps the window's own picture apart from what lies over
// it (Composite), so the editor is never in it. Damage tells of new frames.
#include "pengvin.h"
#include "platform.h"
#include "ve/capture.h"
#include "ve/paths.h"

#include <windows.h>
#include <xcb/composite.h>
#include <xcb/damage.h>
#include <xcb/shm.h>
#include <xcb/xcb.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <poll.h>
#include <string>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <thread>

void hostLog(const char *fmt, ...);

namespace ve::capture {
namespace {
std::atomic<bool> g_started{false}, g_dead{false}, g_ready{false};
std::atomic<int> g_state{0}; // 0 idle, 1 wanted, 2 done, 3 failed
std::atomic<uint32_t> g_ticket{0};
std::mutex g_lock; // the picture and the error
std::vector<uint8_t> g_out;
uint32_t g_w = 0, g_h = 0;
std::string g_error;
int g_misses = 0;

class Grabber {
public:
  bool open() {
    c_ = xcb_connect(nullptr, nullptr);
    if (xcb_connection_has_error(c_)) return false;
    const xcb_query_extension_reply_t *comp = xcb_get_extension_data(c_, &xcb_composite_id), *dam = xcb_get_extension_data(c_, &xcb_damage_id);
    if (!comp || !comp->present || !dam || !dam->present) return false;
    free(xcb_composite_query_version_reply(c_, xcb_composite_query_version(c_, 0, 4), nullptr));
    free(xcb_damage_query_version_reply(c_, xcb_damage_query_version(c_, 1, 1), nullptr));
    damaged_ = dam->first_event + XCB_DAMAGE_NOTIFY;
    const xcb_query_extension_reply_t *shm = xcb_get_extension_data(c_, &xcb_shm_id);
    shm_ = shm && shm->present;
    return true;
  }
  int fd() const { return xcb_get_file_descriptor(c_); }
  bool lost() const { return xcb_connection_has_error(c_) != 0; }

  void follow(uint32_t win) {
    if (win == win_) return;
    // The old window is gone, and with it what was asked of it.
    win_ = win;
    damage_ = 0;
    g_ready = false;
    if (!win) return;
    xcb_composite_redirect_window(c_, win, XCB_COMPOSITE_REDIRECT_AUTOMATIC); // a picture of its own, compositor or not
    damage_ = xcb_generate_id(c_);
    xcb_damage_create(c_, damage_, win, XCB_DAMAGE_REPORT_LEVEL_NON_EMPTY);
    xcb_flush(c_);
  }
  int frames() { // new ones since the last call
    int n = 0;
    while (xcb_generic_event_t *e = xcb_poll_for_event(c_)) {
      if ((e->response_type & 0x7F) == damaged_ && reinterpret_cast<xcb_damage_notify_event_t *>(e)->damage == damage_) {
        ++n;
        xcb_damage_subtract(c_, damage_, XCB_NONE, XCB_NONE);
      }
      free(e);
    }
    if (n) xcb_flush(c_);
    return n;
  }

  const char *grab(std::vector<uint8_t> &out, uint32_t &w, uint32_t &h) {
    xcb_get_geometry_reply_t *g = xcb_get_geometry_reply(c_, xcb_get_geometry(c_, win_), nullptr);
    xcb_get_window_attributes_reply_t *a = xcb_get_window_attributes_reply(c_, xcb_get_window_attributes(c_, win_), nullptr);
    const char *bad = g && a ? nullptr : "the game's window is gone";
    if (!bad) {
      w = g->width;
      h = g->height;
      const xcb_visualtype_t *v = visual(a->visual);
      const xcb_pixmap_t pix = xcb_generate_id(c_); // named anew each time: a flip gives the window another
      xcb_generic_error_t *e = xcb_request_check(c_, xcb_composite_name_window_pixmap_checked(c_, win_, pix));
      if (e || !v) {
        free(e);
        bad = "the X server has no picture of the game's window";
      } else {
        bad = read(pix, uint32_t(g->border_width), w, h, *v, out);
        xcb_free_pixmap(c_, pix);
      }
    }
    free(g);
    free(a);
    return bad;
  }

private:
  xcb_connection_t *c_ = nullptr;
  uint8_t damaged_ = 0;
  uint32_t win_ = 0, damage_ = 0;
  bool shm_ = false;
  xcb_shm_seg_t seg_ = 0;
  void *mem_ = nullptr;
  size_t size_ = 0;

  const xcb_visualtype_t *visual(xcb_visualid_t id) {
    for (xcb_screen_iterator_t s = xcb_setup_roots_iterator(xcb_get_setup(c_)); s.rem; xcb_screen_next(&s))
      for (xcb_depth_iterator_t d = xcb_screen_allowed_depths_iterator(s.data); d.rem; xcb_depth_next(&d))
        for (xcb_visualtype_iterator_t v = xcb_depth_visuals_iterator(d.data); v.rem; xcb_visualtype_next(&v))
          if (v.data->visual_id == id) return v.data;
    return nullptr;
  }
  bool room(size_t n) {
    if (!shm_) return false;
    if (n <= size_) return true;
    if (seg_) xcb_shm_detach(c_, seg_), shmdt(mem_);
    seg_ = 0;
    size_ = 0;
    const int id = shmget(IPC_PRIVATE, n, IPC_CREAT | 0600);
    if (id < 0) return shm_ = false;
    mem_ = shmat(id, nullptr, 0);
    if (mem_ != reinterpret_cast<void *>(-1)) {
      seg_ = xcb_generate_id(c_);
      if (xcb_generic_error_t *e = xcb_request_check(c_, xcb_shm_attach_checked(c_, seg_, uint32_t(id), 0))) {
        free(e);
        shmdt(mem_);
        seg_ = 0;
      } else size_ = n;
    }
    shmctl(id, IPC_RMID, nullptr);
    return shm_ = seg_ != 0;
  }
  const char *read(xcb_pixmap_t pix, uint32_t border, uint32_t w, uint32_t h, const xcb_visualtype_t &v, std::vector<uint8_t> &out) {
    const size_t all = size_t(w) * h * 4;
    const uint8_t *px = nullptr;
    void *owned = nullptr;
    if (room(all)) {
      xcb_shm_get_image_reply_t *r = xcb_shm_get_image_reply(
          c_, xcb_shm_get_image(c_, pix, int16_t(border), int16_t(border), uint16_t(w), uint16_t(h), ~0u, XCB_IMAGE_FORMAT_Z_PIXMAP, seg_, 0), nullptr);
      if (r && r->size >= all) px = static_cast<uint8_t *>(mem_);
      free(r);
    }
    if (!px) {
      xcb_get_image_reply_t *r = xcb_get_image_reply(
          c_, xcb_get_image(c_, XCB_IMAGE_FORMAT_Z_PIXMAP, pix, int16_t(border), int16_t(border), uint16_t(w), uint16_t(h), ~0u), nullptr);
      if (r && size_t(xcb_get_image_data_length(r)) >= all) px = xcb_get_image_data(r);
      owned = r;
    }
    if (!px) {
      free(owned);
      return "the picture couldn't be read from the X server";
    }
    // 8 or 10 bits a colour, in whatever order.
    const int rs = __builtin_ctz(v.red_mask), gs = __builtin_ctz(v.green_mask), bs = __builtin_ctz(v.blue_mask);
    const int more = __builtin_popcount(v.red_mask) - 8;
    if (more < 0) {
      free(owned);
      return "the screen has fewer than 24 bits a pixel";
    }
    out.resize(all);
    const uint32_t *s = reinterpret_cast<const uint32_t *>(px);
    for (size_t i = 0, n = size_t(w) * h; i < n; ++i) {
      out[i * 4] = uint8_t(s[i] >> (rs + more));
      out[i * 4 + 1] = uint8_t(s[i] >> (gs + more));
      out[i * 4 + 2] = uint8_t(s[i] >> (bs + more));
      out[i * 4 + 3] = 255;
    }
    free(owned);
    return nullptr;
  }
};

// PengVIn reads its frames back itself, without its mods' overlays. All on the script thread.
int g_left = 0;
uint32_t g_seq = 0;
void ask(const pengvin_host_api_t *h) {
  if (!++g_seq) ++g_seq;
  h->gpu_ext.card_grab_request_cropped(h->gpu_ext.ctx, g_seq, false, nullptr);
}
void take() {
  const pengvin_host_api_t *h = lnx::pv::host();
  if (!h) {
    g_error = "PengVIn is closing";
    g_state = 3;
    return;
  }
  if (g_state != 1 || !h->gpu_ext.card_grab_has_ready(h->gpu_ext.ctx)) return;
  struct Got { bool ours = false, some = false; } got;
  h->gpu_ext.card_grab_take_cropped(
      h->gpu_ext.ctx,
      [](uintptr_t u, uint32_t seq, uint32_t w, uint32_t hh, bool, const uint32_t (*)[4], const uint8_t *px, size_t n) {
        auto *o = reinterpret_cast<Got *>(u);
        o->ours = seq == g_seq;
        o->some = w && hh && px && n >= size_t(w) * hh * 4;
        if (!o->ours || !o->some || g_left > 1) return;
        g_out.assign(px, px + size_t(w) * hh * 4);
        for (size_t i = 3; i < g_out.size(); i += 4) g_out[i] = 255;
        g_w = w;
        g_h = hh;
      },
      reinterpret_cast<uintptr_t>(&got));
  if (!got.ours) return; // one given up on
  if (!got.some) { // a frame it couldn't read: the next
    if (++g_misses > 30) g_error = "PengVIn couldn't read the picture back", g_state = 3;
    else ask(h);
  } else if (--g_left > 0) ask(h);
  else g_state = 2;
}

void loop() {
  Grabber x;
  if (!x.open()) {
    hostLog("capture: this X server lacks Composite or Damage: no pictures, no export");
    g_dead = true;
    return;
  }
  const int skip = std::max(1, paths::iniInt("CaptureFrames", 2)); // frames on their way when it is asked for
  uint32_t ticket = 0;
  int seen = 0;
  while (!x.lost()) {
    pollfd p{x.fd(), POLLIN, 0};
    poll(&p, 1, 5);
    x.follow(lnx::gameWindow().id);
    const int n = x.frames();
    if (n) g_ready = true;
    if (g_state != 1) continue;
    if (ticket != g_ticket) ticket = g_ticket, seen = 0;
    else seen += n;
    if (seen < skip) continue;
    std::vector<uint8_t> px;
    uint32_t w = 0, h = 0;
    const char *bad = x.grab(px, w, h);
    std::lock_guard<std::mutex> l(g_lock);
    if (g_state != 1 || ticket != g_ticket) continue; // given up on meanwhile
    if (bad) g_error = bad;
    else g_out.swap(px), g_w = w, g_h = h;
    g_state = bad ? 3 : 2;
  }
  g_dead = true;
  g_ready = false;
}
} // namespace

bool install() {
  if (lnx::pv::loaded()) return lnx::pv::host() != nullptr;
  if (!g_started.exchange(true)) std::thread(loop).detach();
  return !g_dead && lnx::gameWindow().id != 0;
}
bool ready() {
  if (!lnx::pv::loaded()) return g_ready;
  const pengvin_host_api_t *h = lnx::pv::host();
  uint32_t w = 0, hh = 0;
  return h && h->gpu_ext.card_grab_last_extent(h->gpu_ext.ctx, &w, &hh);
}
void request() {
  std::lock_guard<std::mutex> l(g_lock);
  ++g_ticket;
  g_state = 1;
  if (const pengvin_host_api_t *h = lnx::pv::host()) {
    g_left = std::max(1, paths::iniInt("CaptureFrames", 2)); // frames on their way when it is asked for
    g_misses = 0;
    ask(h);
  }
}
void cancel() {
  std::lock_guard<std::mutex> l(g_lock);
  g_state = 0;
}
bool done() {
  if (lnx::pv::loaded()) take();
  return g_state >= 2;
}
bool ok() { return g_state == 2; }
const std::vector<uint8_t> &pixels() { return g_out; } // the thread leaves it alone until the next request
uint32_t width() { return g_w; }
uint32_t height() { return g_h; }
const char *lastError() {
  static std::string s;
  std::lock_guard<std::mutex> l(g_lock);
  s = g_error;
  return s.c_str();
}
} // namespace ve::capture
