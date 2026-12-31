// ViceEditor on Linux - keyboard, mouse, controllers and the game's window
// (src/input.h, platform.h). One thread of its own talks to the X server:
//   window    the largest one of this process, by _NET_WM_PID
//   keys      XInput2 raw events, only while the game is in front
//   mouse     the pointer's place, asked for every few ms; clicks and the wheel raw
//   blocking  the keyboard and pointer are grabbed, so the game isn't told
//   pads      evdev, every controller as one
// The game has to run on X11 or XWayland: Wayland itself tells no program where
// another's window is, or lets it draw over one. PengVIn is the exception: it tells
// its mods all of this itself (the pv part below), and none of the X11 is used.
#include "input.h"
#include "game.h"
#include "pengvin.h"
#include "platform.h"
#include "probe.h"

#include <xcb/xcb.h>
#include <xcb/xinput.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <mutex>
#include <poll.h>
#include <sys/ioctl.h>
#include <thread>
#include <unistd.h>

namespace {

// ---- Shared with the script thread ------------------------------------------------
std::mutex g_winLock;
lnx::GameWindow g_win;
std::string g_note = "not looked yet";
std::atomic<bool> g_running{false}, g_front{false};
std::atomic<unsigned long long> g_heartbeat{0}, g_blockAt{0}, g_curAt{0};
std::atomic<unsigned> g_block{0};
std::atomic<bool> g_down[256];
std::atomic<int> g_press[256];
std::atomic<long> g_mx{0}, g_my{0}, g_wheel{0}, g_curX{0}, g_curY{0};
std::atomic<bool> g_capture{false}, g_curOn{false}, g_curMoved{false}, g_alive{false};
std::atomic<unsigned> g_btnDown{0}, g_btnPress{0};
std::atomic<bool> g_fullPause{false}, g_fullPauseReleased{false};
std::atomic<int> g_pauseKey1{0}, g_pauseKey2{0};
std::mutex g_padLock;
input::Pad g_padNow;

unsigned blocking() { return GetTickCount64() - g_blockAt.load() < 500 ? g_block.load() : 0; }
bool pointerWanted() { return g_curOn.load() && GetTickCount64() - g_curAt.load() < 500; }

template <class T> struct Reply { // xcb's replies are malloc'ed
  T *p;
  explicit Reply(T *q) : p(q) {}
  ~Reply() { free(p); }
  T *operator->() const { return p; }
  explicit operator bool() const { return p != nullptr; }
};

// ---- Keys -------------------------------------------------------------------------------
int vkOfSym(uint32_t s) {
  if (s >= 'a' && s <= 'z') return int(s - 'a' + 'A');
  if (s >= 'A' && s <= 'Z') return int(s);
  if (s >= '0' && s <= '9') return int(s);
  if (s >= 0xFFBE && s <= 0xFFD5) return VK_F1 + int(s - 0xFFBE); // F1-F24
  if (s >= 0xFFB0 && s <= 0xFFB9) return VK_NUMPAD0 + int(s - 0xFFB0);
  switch (s) {
  case 0xFF08: return VK_BACK;     case 0xFF09: return VK_TAB;      case 0xFF0D: return VK_RETURN;  case 0xFF8D: return VK_RETURN;
  case 0xFF13: return VK_PAUSE;    case 0xFF14: return VK_SCROLL;   case 0xFF1B: return VK_ESCAPE;  case 0xFF50: return VK_HOME;
  case 0xFF51: return VK_LEFT;     case 0xFF52: return VK_UP;       case 0xFF53: return VK_RIGHT;   case 0xFF54: return VK_DOWN;
  case 0xFF55: return VK_PRIOR;    case 0xFF56: return VK_NEXT;     case 0xFF57: return VK_END;     case 0xFF61: return VK_SNAPSHOT;
  case 0xFF63: return VK_INSERT;   case 0xFF67: return VK_APPS;     case 0xFF7F: return VK_NUMLOCK; case 0xFFFF: return VK_DELETE;
  case 0xFFAA: return VK_MULTIPLY; case 0xFFAB: return VK_ADD;      case 0xFFAC: return VK_SEPARATOR; case 0xFFAD: return VK_SUBTRACT;
  case 0xFFAE: return VK_DECIMAL;  case 0xFFAF: return VK_DIVIDE;   case 0xFFE1: return VK_LSHIFT;  case 0xFFE2: return VK_RSHIFT;
  case 0xFFE3: return VK_LCONTROL; case 0xFFE4: return VK_RCONTROL; case 0xFFE5: return VK_CAPITAL; case 0xFFE9: return VK_LMENU;
  case 0xFFEA: case 0xFE03: return VK_RMENU; case 0xFFEB: return VK_LWIN; case 0xFFEC: return VK_RWIN; case ' ': return VK_SPACE;
  }
  return 0;
}
// Keys that are punctuation somewhere go by their place, as Windows' codes do on a
// US keyboard: [ and ] are beside P whatever is printed on them.
int vkOfPlace(int code) { // evdev
  switch (code) {
  case KEY_MINUS: return VK_OEM_MINUS;     case KEY_EQUAL: return VK_OEM_PLUS;       case KEY_LEFTBRACE: return VK_OEM_4;
  case KEY_RIGHTBRACE: return VK_OEM_6;    case KEY_SEMICOLON: return VK_OEM_1;      case KEY_APOSTROPHE: return VK_OEM_7;
  case KEY_GRAVE: return VK_OEM_3;         case KEY_BACKSLASH: return VK_OEM_5;      case KEY_COMMA: return VK_OEM_COMMA;
  case KEY_DOT: return VK_OEM_PERIOD;      case KEY_SLASH: return VK_OEM_2;          case KEY_102ND: return VK_OEM_102;
  case KEY_KP0: return VK_NUMPAD0;         case KEY_KP1: return VK_NUMPAD1;          case KEY_KP2: return VK_NUMPAD2;
  case KEY_KP3: return VK_NUMPAD3;         case KEY_KP4: return VK_NUMPAD4;          case KEY_KP5: return VK_NUMPAD5;
  case KEY_KP6: return VK_NUMPAD6;         case KEY_KP7: return VK_NUMPAD7;          case KEY_KP8: return VK_NUMPAD8;
  case KEY_KP9: return VK_NUMPAD9;         case KEY_KPDOT: return VK_DECIMAL;
  }
  return code >= KEY_1 && code <= KEY_9 ? '1' + code - KEY_1 : code == KEY_0 ? '0' : 0;
}

// ---- Controllers -------------------------------------------------------------------------
class Pads {
public:
  void look() { // for new ones
    DIR *d = opendir("/dev/input");
    if (!d) return;
    while (dirent *e = readdir(d)) {
      if (strncmp(e->d_name, "event", 5) != 0) continue;
      const std::string p = std::string("/dev/input/") + e->d_name;
      if (std::any_of(pads_.begin(), pads_.end(), [&](const One &o) { return o.path == p; })) continue;
      const int fd = open(p.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
      if (fd < 0) continue;
      uint8_t keys[KEY_MAX / 8 + 1] = {};
      ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys);
      if (!(keys[BTN_GAMEPAD / 8] >> (BTN_GAMEPAD % 8) & 1)) {
        close(fd);
        continue;
      }
      pads_.push_back({p, fd});
      game::log("input: controller in (%s)", e->d_name);
    }
    closedir(d);
  }
  void read() {
    input::Pad all;
    for (size_t i = 0; i < pads_.size();) {
      input_event ev[32];
      ssize_t n;
      while ((n = ::read(pads_[i].fd, ev, sizeof(ev))) > 0) {} // its state is asked for below
      if (n < 0 && errno == ENODEV) {
        game::log("input: controller gone");
        close(pads_[i].fd);
        pads_.erase(pads_.begin() + long(i));
        continue;
      }
      one(pads_[i].fd, all);
      ++i;
    }
    std::lock_guard<std::mutex> l(g_padLock);
    g_padNow = all;
  }
  ~Pads() {
    for (One &o : pads_) close(o.fd);
  }

private:
  struct One { std::string path; int fd; };
  std::vector<One> pads_;

  static float axis(int fd, int code, bool stick, bool *there = nullptr) {
    input_absinfo a{};
    const bool ok = ioctl(fd, EVIOCGABS(code), &a) == 0 && a.maximum > a.minimum;
    if (there) *there = ok;
    if (!ok) return 0;
    const float v = float(a.value - a.minimum) / float(a.maximum - a.minimum);
    if (!stick) return v;
    const float f = v * 2.f - 1.f, dz = 0.18f;
    return fabsf(f) < dz ? 0.f : (f > 0 ? f - dz : f + dz) / (1.f - dz);
  }
  static void one(int fd, input::Pad &p) {
    uint8_t k[KEY_MAX / 8 + 1] = {};
    if (ioctl(fd, EVIOCGKEY(sizeof(k)), k) < 0) return;
    auto on = [&](int c) { return (k[c / 8] >> (c % 8) & 1) != 0; };
    p.connected = true;
    static const struct { int code; WORD bit; } kMap[] = { // XInput's bits
        {BTN_SOUTH, 0x1000}, {BTN_EAST, 0x2000}, {BTN_TL, 0x0100}, {BTN_TR, 0x0200}, {BTN_START, 0x0010}, {BTN_SELECT, 0x0020},
        {BTN_THUMBL, 0x0040}, {BTN_THUMBR, 0x0080}, {BTN_DPAD_UP, 1}, {BTN_DPAD_DOWN, 2}, {BTN_DPAD_LEFT, 4}, {BTN_DPAD_RIGHT, 8}};
    for (const auto &m : kMap)
      if (on(m.code)) p.buttons |= m.bit;
    // Xbox pads say X for the left button and Y for the top one; Sony's go by place.
    input_id id{};
    ioctl(fd, EVIOCGID, &id);
    const bool sony = id.vendor == 0x054C;
    if (on(sony ? BTN_WEST : BTN_X)) p.buttons |= 0x4000;
    if (on(sony ? BTN_NORTH : BTN_Y)) p.buttons |= 0x8000;
    input_absinfo h{};
    if (ioctl(fd, EVIOCGABS(ABS_HAT0X), &h) == 0 && h.value) p.buttons |= h.value < 0 ? 4 : 8;
    if (ioctl(fd, EVIOCGABS(ABS_HAT0Y), &h) == 0 && h.value) p.buttons |= h.value < 0 ? 1 : 2;
    auto far_ = [](float &to, float v) { if (fabsf(v) > fabsf(to)) to = v; };
    far_(p.lx, axis(fd, ABS_X, true));
    far_(p.ly, -axis(fd, ABS_Y, true));
    bool z = false, gas = false;
    const float lt = axis(fd, ABS_Z, false, &z), brake = axis(fd, ABS_BRAKE, false, &gas);
    if (gas) { // Bluetooth Xbox pads: the right stick is on Z / RZ
      far_(p.rx, axis(fd, ABS_Z, true));
      far_(p.ry, -axis(fd, ABS_RZ, true));
      far_(p.lt, brake);
      far_(p.rt, axis(fd, ABS_GAS, false));
    } else {
      far_(p.rx, axis(fd, ABS_RX, true));
      far_(p.ry, -axis(fd, ABS_RY, true));
      far_(p.lt, z ? lt : on(BTN_TL2) ? 1.f : 0.f);
      far_(p.rt, z ? axis(fd, ABS_RZ, false) : on(BTN_TR2) ? 1.f : 0.f);
    }
  }
};

// ---- The X server ----------------------------------------------------------------------------
class Server {
public:
  bool open() {
    int screen = 0;
    c_ = xcb_connect(nullptr, &screen);
    if (xcb_connection_has_error(c_)) return note("no X server (DISPLAY)"), false;
    xcb_screen_iterator_t it = xcb_setup_roots_iterator(xcb_get_setup(c_));
    for (; screen > 0 && it.rem; --screen) xcb_screen_next(&it);
    root_ = it.data->root;
    pidAtom_ = atom("_NET_WM_PID");
    const xcb_query_extension_reply_t *x = xcb_get_extension_data(c_, &xcb_input_id);
    if (!x || !x->present) return note("the X server has no XInput"), false;
    xi_ = x->major_opcode;
    free(xcb_input_xi_query_version_reply(c_, xcb_input_xi_query_version(c_, 2, 2), nullptr));
    struct { xcb_input_event_mask_t head; uint32_t mask; } m{{XCB_INPUT_DEVICE_ALL_MASTER, 1},
        XCB_INPUT_XI_EVENT_MASK_RAW_KEY_PRESS | XCB_INPUT_XI_EVENT_MASK_RAW_KEY_RELEASE | XCB_INPUT_XI_EVENT_MASK_RAW_BUTTON_PRESS |
            XCB_INPUT_XI_EVENT_MASK_RAW_BUTTON_RELEASE};
    xcb_input_xi_select_events(c_, root_, 1, &m.head);
    readKeys();
    // A pointer that can't be seen: the editor draws its own.
    const xcb_pixmap_t none = xcb_generate_id(c_);
    xcb_create_pixmap(c_, 1, none, root_, 1, 1);
    const xcb_gcontext_t gc = xcb_generate_id(c_);
    const uint32_t zero = 0;
    xcb_create_gc(c_, gc, none, XCB_GC_FOREGROUND, &zero);
    const xcb_rectangle_t r{0, 0, 1, 1};
    xcb_poly_fill_rectangle(c_, none, gc, 1, &r);
    blank_ = xcb_generate_id(c_);
    xcb_create_cursor(c_, blank_, none, none, 0, 0, 0, 0, 0, 0, 0, 0);
    xcb_free_gc(c_, gc);
    xcb_free_pixmap(c_, none);
    xcb_flush(c_);
    note("no window of the game's on the X server. If it runs on Wayland, start it with SDL_VIDEODRIVER=x11 (or WAYLAND_DISPLAY unset)");
    return true;
  }
  void close() {
    grab(false);
    xcb_disconnect(c_);
  }
  bool lost() const { return xcb_connection_has_error(c_) != 0; }
  int fd() const { return xcb_get_file_descriptor(c_); }

  void window() { // where it is; every 100 ms
    if (!placeOf(win_.id, win_) && (++missed_ >= 10 || win_.id)) {
      missed_ = 0;
      win_ = {};
      search(root_, 0);
      if (win_.id) {
        placeOf(win_.id, win_);
        game::log("input: the game's window is 0x%x, %dx%d", win_.id, win_.w, win_.h);
      }
    }
    win_.front = win_.id && focused();
    if (!win_.front && g_front.load())
      for (auto &d : g_down) d = false; // released where we aren't told
    g_front = win_.front;
    std::lock_guard<std::mutex> l(g_winLock);
    g_win = win_;
  }

  void events() {
    while (xcb_generic_event_t *e = xcb_poll_for_event(c_)) {
      if ((e->response_type & 0x7F) == XCB_MAPPING_NOTIFY) readKeys();
      auto *g = reinterpret_cast<xcb_ge_generic_event_t *>(e);
      if ((e->response_type & 0x7F) == XCB_GE_GENERIC && g->extension == xi_) {
        auto *k = reinterpret_cast<xcb_input_raw_key_press_event_t *>(e);
        switch (g->event_type) {
        case XCB_INPUT_RAW_KEY_PRESS: key(k->detail, true); break;
        case XCB_INPUT_RAW_KEY_RELEASE: key(k->detail, false); break;
        case XCB_INPUT_RAW_BUTTON_PRESS: button(k->detail, true); break;
        case XCB_INPUT_RAW_BUTTON_RELEASE: button(k->detail, false); break;
        }
      }
      free(e);
    }
  }

  void pointer() {
    const unsigned b = blocking();
    grab(win_.front && (b & (input::kBlockKeys | input::kBlockMouse)) != 0);
    const bool cap = g_capture.load() && win_.front, cur = pointerWanted() && win_.front;
    if (!cap && !cur) {
      last_ = false;
      return;
    }
    Reply<xcb_query_pointer_reply_t> p(xcb_query_pointer_reply(c_, xcb_query_pointer(c_, win_.id), nullptr));
    if (!p) return;
    const int x = p->win_x, y = p->win_y;
    if (last_ && (x != lx_ || y != ly_)) {
      if (cap) {
        g_mx += x - lx_;
        g_my += y - ly_;
        g_alive = true;
      }
      if (cur) g_curMoved = true;
    }
    lx_ = x;
    ly_ = y;
    last_ = true;
    if (cur) {
      g_curX = std::clamp(x, 0, std::max(0, win_.w - 1));
      g_curY = std::clamp(y, 0, std::max(0, win_.h - 1));
    }
    // Back to the middle before an edge stops it.
    if (cap && (abs(x - win_.w / 2) > win_.w / 4 || abs(y - win_.h / 2) > win_.h / 4)) {
      lx_ = win_.w / 2;
      ly_ = win_.h / 2;
      xcb_warp_pointer(c_, XCB_NONE, win_.id, 0, 0, 0, 0, int16_t(lx_), int16_t(ly_));
    }
    xcb_flush(c_);
  }

private:
  xcb_connection_t *c_ = nullptr;
  xcb_window_t root_ = 0;
  xcb_atom_t pidAtom_ = 0;
  xcb_cursor_t blank_ = 0;
  uint8_t xi_ = 0;
  uint8_t vk_[256] = {};
  lnx::GameWindow win_;
  int missed_ = 10, lx_ = 0, ly_ = 0;
  bool grabbed_ = false, last_ = false;
  ULONGLONG retry_ = 0;

  static void note(const char *s) {
    std::lock_guard<std::mutex> l(g_winLock);
    g_note = s;
  }
  xcb_atom_t atom(const char *name) {
    Reply<xcb_intern_atom_reply_t> r(xcb_intern_atom_reply(c_, xcb_intern_atom(c_, 0, uint16_t(strlen(name)), name), nullptr));
    return r ? r->atom : 0;
  }
  void readKeys() {
    const xcb_setup_t *s = xcb_get_setup(c_);
    const int from = s->min_keycode, n = s->max_keycode - from + 1;
    Reply<xcb_get_keyboard_mapping_reply_t> r(xcb_get_keyboard_mapping_reply(c_, xcb_get_keyboard_mapping(c_, uint8_t(from), uint8_t(n)), nullptr));
    if (!r) return;
    const xcb_keysym_t *sym = xcb_get_keyboard_mapping_keysyms(r.p);
    for (int i = 0; i < n; ++i) {
      const int place = vkOfPlace(from + i - 8), named = vkOfSym(sym[i * r->keysyms_per_keycode]);
      // A letter where the US layout has a sign is that letter (AZERTY's M).
      vk_[from + i] = uint8_t(place && !(named >= 'A' && named <= 'Z') ? place : named);
    }
  }
  bool ours(xcb_window_t w) {
    Reply<xcb_get_property_reply_t> r(xcb_get_property_reply(c_, xcb_get_property(c_, 0, w, pidAtom_, XCB_ATOM_CARDINAL, 0, 1), nullptr));
    return r && r->format == 32 && xcb_get_property_value_length(r.p) == 4 && *static_cast<uint32_t *>(xcb_get_property_value(r.p)) == uint32_t(getpid());
  }
  bool placeOf(xcb_window_t w, lnx::GameWindow &o) {
    if (!w) return false;
    Reply<xcb_get_window_attributes_reply_t> a(xcb_get_window_attributes_reply(c_, xcb_get_window_attributes(c_, w), nullptr));
    Reply<xcb_get_geometry_reply_t> g(xcb_get_geometry_reply(c_, xcb_get_geometry(c_, w), nullptr));
    if (!a || !g || a->map_state != XCB_MAP_STATE_VIEWABLE) return false;
    Reply<xcb_translate_coordinates_reply_t> t(xcb_translate_coordinates_reply(c_, xcb_translate_coordinates(c_, w, root_, 0, 0), nullptr));
    if (!t) return false;
    o.x = t->dst_x;
    o.y = t->dst_y;
    o.w = g->width;
    o.h = g->height;
    return true;
  }
  void search(xcb_window_t at, int depth) {
    Reply<xcb_query_tree_reply_t> r(xcb_query_tree_reply(c_, xcb_query_tree(c_, at), nullptr));
    if (!r || depth > 4) return;
    const xcb_window_t *kids = xcb_query_tree_children(r.p);
    for (int i = 0; i < xcb_query_tree_children_length(r.p); ++i) {
      if (ours(kids[i])) {
        Reply<xcb_get_window_attributes_reply_t> a(xcb_get_window_attributes_reply(c_, xcb_get_window_attributes(c_, kids[i]), nullptr));
        lnx::GameWindow o;
        // Overlays, ours and others', aren't the window manager's.
        if (a && !a->override_redirect && placeOf(kids[i], o) && o.w * o.h > win_.w * win_.h) {
          win_ = o;
          win_.id = kids[i];
        }
      } else search(kids[i], depth + 1);
    }
  }
  bool focused() {
    Reply<xcb_get_input_focus_reply_t> f(xcb_get_input_focus_reply(c_, xcb_get_input_focus(c_), nullptr));
    xcb_window_t w = f ? f->focus : 0;
    for (int i = 0; i < 6 && w > 1 && w != root_; ++i) { // the focus may be on a child of it
      if (w == win_.id) return true;
      Reply<xcb_query_tree_reply_t> t(xcb_query_tree_reply(c_, xcb_query_tree(c_, w), nullptr));
      w = t ? t->parent : 0;
    }
    return false;
  }
  void grab(bool on) {
    if (on == grabbed_) return;
    if (!on) {
      xcb_ungrab_keyboard(c_, XCB_CURRENT_TIME);
      xcb_ungrab_pointer(c_, XCB_CURRENT_TIME);
      xcb_flush(c_);
      grabbed_ = false;
      return;
    }
    if (GetTickCount64() < retry_) return;
    Reply<xcb_grab_keyboard_reply_t> k(xcb_grab_keyboard_reply(
        c_, xcb_grab_keyboard(c_, 0, win_.id, XCB_CURRENT_TIME, XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC), nullptr));
    Reply<xcb_grab_pointer_reply_t> p(xcb_grab_pointer_reply(
        c_, xcb_grab_pointer(c_, 0, win_.id, XCB_EVENT_MASK_BUTTON_PRESS | XCB_EVENT_MASK_BUTTON_RELEASE, XCB_GRAB_MODE_ASYNC,
                             XCB_GRAB_MODE_ASYNC, win_.id, blank_, XCB_CURRENT_TIME), nullptr));
    grabbed_ = (k && k->status == XCB_GRAB_STATUS_SUCCESS) || (p && p->status == XCB_GRAB_STATUS_SUCCESS);
    static bool s_said = false;
    if ((!k || k->status || !p || p->status) && !s_said) {
      s_said = true;
      game::log("input: the %s can't be kept from the game yet (another program holds it)", !k || k->status ? "keyboard" : "mouse");
    }
    if (!grabbed_) retry_ = GetTickCount64() + 250;
  }
  void key(uint32_t code, bool down) {
    const int vk = code < 256 ? vk_[code] : 0;
    if (!vk) return;
    if (!down) {
      g_down[vk] = false;
      return;
    }
    if (!g_front.load()) return;
    if (!g_down[vk].exchange(true)) ++g_press[vk];
    if (g_fullPause.load() && (vk == g_pauseKey1.load() || vk == g_pauseKey2.load())) {
      g_fullPause = false;
      probe::requestUnpause();
      g_fullPauseReleased = true;
    }
  }
  void button(uint32_t b, bool down) {
    const unsigned bit = b == 1 ? 1 : b == 3 ? 2 : b == 2 ? 4 : 0;
    if (bit && !down) g_btnDown &= ~bit;
    if (!down || !g_front.load()) return;
    if (bit) {
      g_btnDown |= bit;
      g_btnPress |= bit;
    } else if ((b == 4 || b == 5) && (g_capture.load() || pointerWanted())) {
      g_wheel += b == 4 ? WHEEL_DELTA : -WHEEL_DELTA;
    }
  }
};

// ---- PengVIn ------------------------------------------------------------------------------------
std::mutex g_pvPads;
input::Pad g_pvPad[8];
bool g_pvFocus = false, g_pvPointer = false, g_pvHidden = false; // what is asked of it; the title's script thread
float g_pvX = -1, g_pvY = -1;

void pvLoop() { // what has to go on while the game's scripts don't
  while (lnx::pv::host()) {
    const unsigned long long age = GetTickCount64() - g_heartbeat.load();
    probe::tickFromThread(age);
    if (age > (probe::enabled.load() || probe::watchdogArmed() || g_fullPause.load() ? 3600000ull : 30000ull)) break;
    Sleep(4);
  }
  g_running = false;
}

void loop() {
  Server x;
  const bool there = x.open();
  if (!there) game::log("input: %s; the editor can't show, and the keyboard and mouse can't be read", lnx::sessionNote().c_str());
  Pads pads;
  ULONGLONG window = 0, look = 0;
  while (!there || !x.lost()) {
    pollfd p{there ? x.fd() : -1, POLLIN, 0};
    poll(&p, 1, 4);
    const ULONGLONG now = GetTickCount64();
    const unsigned long long age = now - g_heartbeat.load();
    probe::tickFromThread(age);
    if (there) {
      if (now >= window) window = now + 100, x.window();
      x.events();
      x.pointer();
    }
    if (now >= look) look = now + 3000, pads.look();
    pads.read();
    // The script loop is gone for good, or the game is leaving.
    if (age > (probe::enabled.load() || probe::watchdogArmed() || g_fullPause.load() ? 3600000ull : 30000ull)) break;
  }
  if (there) {
    if (x.lost()) game::log("input: the X server went away");
    else x.close();
  }
  g_front = false;
  {
    std::lock_guard<std::mutex> l(g_winLock);
    g_win = {};
  }
  g_running = false;
}

} // namespace

namespace lnx {
GameWindow gameWindow() {
  std::lock_guard<std::mutex> l(g_winLock);
  return g_win;
}
std::string sessionNote() {
  std::lock_guard<std::mutex> l(g_winLock);
  return g_note;
}
void startX11() {
  g_heartbeat = GetTickCount64();
  if (!g_running.exchange(true)) std::thread(pv::loaded() ? pvLoop : loop).detach();
}
bool drawsPointer() { return !pv::loaded(); }

namespace pv {
void onSize(int w, int h) {
  std::lock_guard<std::mutex> l(g_winLock);
  g_win.id = 1;
  g_win.w = w;
  g_win.h = h;
}
void onKey(int vk, bool down, bool repeat) {
  if (vk <= 0 || vk > 255) return;
  if (!down) {
    g_down[vk] = false;
    return;
  }
  if (repeat) return;
  if (!g_down[vk].exchange(true)) ++g_press[vk];
  if (g_fullPause.load() && (vk == g_pauseKey1.load() || vk == g_pauseKey2.load())) {
    g_fullPause = false;
    probe::requestUnpause();
    g_fullPauseReleased = true;
  }
}
void onMouse(unsigned buttons, int dx, int dy, int notches) { // the bits are ours: left, right, middle
  const unsigned now = buttons & 7, was = g_btnDown.exchange(now);
  g_btnPress |= now & ~was;
  if (g_capture.load() && (dx || dy)) {
    g_mx += dx;
    g_my += dy;
    g_alive = true;
  }
  if (g_capture.load() || pointerWanted()) g_wheel += notches * WHEEL_DELTA;
}
bool mouseTaken() { return (blocking() & input::kBlockMouse) != 0; }
uint32_t onPad(uint32_t slot, bool connected, pengvin_pad_t *p) {
  if (slot >= 8 || !p) return 0;
  input::Pad now;
  now.connected = connected;
  if (connected) {
    static const struct { uint32_t from; WORD to; } kMap[] = {{PENGVIN_PAD_A, 0x1000}, {PENGVIN_PAD_B, 0x2000}, {PENGVIN_PAD_X, 0x4000},
        {PENGVIN_PAD_Y, 0x8000}, {PENGVIN_PAD_LEFT_SHOULDER, 0x0100}, {PENGVIN_PAD_RIGHT_SHOULDER, 0x0200}, {PENGVIN_PAD_MENU, 0x0010},
        {PENGVIN_PAD_VIEW, 0x0020}, {PENGVIN_PAD_LEFT_THUMB, 0x0040}, {PENGVIN_PAD_RIGHT_THUMB, 0x0080}, {PENGVIN_PAD_DPAD_UP, 1},
        {PENGVIN_PAD_DPAD_DOWN, 2}, {PENGVIN_PAD_DPAD_LEFT, 4}, {PENGVIN_PAD_DPAD_RIGHT, 8}};
    for (const auto &m : kMap)
      if (p->buttons & m.from) now.buttons |= m.to;
    auto stick = [](float f) { const float dz = 0.18f; return fabsf(f) < dz ? 0.f : (f > 0 ? f - dz : f + dz) / (1.f - dz); };
    now.lx = stick(p->left_x), now.ly = stick(p->left_y), now.rx = stick(p->right_x), now.ry = stick(p->right_y);
    now.lt = p->left_trigger, now.rt = p->right_trigger;
  }
  {
    std::lock_guard<std::mutex> l(g_pvPads);
    g_pvPad[slot] = now;
    input::Pad all; // every controller as one
    auto far_ = [](float &to, float v) { if (fabsf(v) > fabsf(to)) to = v; };
    for (const input::Pad &o : g_pvPad) {
      if (!o.connected) continue;
      all.connected = true;
      all.buttons |= o.buttons;
      far_(all.lx, o.lx), far_(all.ly, o.ly), far_(all.rx, o.rx), far_(all.ry, o.ry), far_(all.lt, o.lt), far_(all.rt, o.rt);
    }
    std::lock_guard<std::mutex> k(g_padLock);
    g_padNow = all;
  }
  const unsigned b = blocking();
  uint32_t keep = 0;
  if (b & input::kBlockPad) {
    p->left_x = p->left_y = p->right_x = p->right_y = p->left_trigger = p->right_trigger = 0;
    keep = PENGVIN_PAD_ALL_BUTTONS & ~(PENGVIN_PAD_MENU | PENGVIN_PAD_VIEW);
  }
  if (b & input::kBlockMenu) keep |= PENGVIN_PAD_MENU | PENGVIN_PAD_VIEW;
  return keep;
}
void onTick() { // every tick: what is kept from the game lapses with the next
  const pengvin_host_api_t *h = host();
  if (!h) return;
  const bool front = h->input.window_focused();
  if (!front && g_front.load())
    for (auto &d : g_down) d = false;
  g_front = front;
  {
    std::lock_guard<std::mutex> l(g_winLock);
    g_win.front = front && g_win.id;
  }
  const unsigned b = blocking();
  if (b & input::kBlockKeys) {
    if (b & input::kBlockMenu) h->input.block_title(h->input.ctx, PENGVIN_BLOCK_KEYBOARD);
    else // as the Windows build: Esc and the F-keys still reach the game
      for (int vk = 1; vk < 256; ++vk)
        if (vk != VK_ESCAPE && (vk < VK_F1 || vk > VK_F1 + 23)) h->input_ext.block_key(h->input_ext.ctx, uint8_t(vk));
  } else if (b & input::kBlockMenu) h->input_ext.block_key(h->input_ext.ctx, VK_ESCAPE);
  if (b & input::kBlockMouse) h->input.block_title(h->input.ctx, PENGVIN_BLOCK_MOUSE);
  // While the editor is up its keys are no other mod's hotkeys.
  const bool focus = front && (b & input::kBlockKeys) && (b & input::kBlockMenu);
  if (focus != g_pvFocus) g_pvFocus = h->input.focus(h->input.ctx, focus) && focus;
  const bool pointer = pointerWanted() && front, hidden = g_capture.load() && front && !pointer;
  if (pointer != g_pvPointer) h->input.set_cursor_visible(h->input.ctx, g_pvPointer = pointer);
  if (hidden != g_pvHidden) h->window.set_cursor_hidden(h->window.ctx, g_pvHidden = hidden);
  float x = 0, y = 0;
  uint32_t w = 0, hh = 0;
  h->memory_ext.output_size(h->memory_ext.ctx, &w, &hh);
  if (pointer && w && hh && h->input.pointer_pos(&x, &y)) { // in the picture's own pixels
    const lnx::GameWindow at = lnx::gameWindow();
    if (g_pvX >= 0 && (x != g_pvX || y != g_pvY)) g_curMoved = true;
    g_pvX = x;
    g_pvY = y;
    g_curX = long(x / float(w) * float(at.w));
    g_curY = long(y / float(hh) * float(at.h));
  }
}
} // namespace pv
} // namespace lnx

// ---- windows.h's idea of the window --------------------------------------------------------------
HWND GetForegroundWindow() {
  const lnx::GameWindow w = lnx::gameWindow();
  return w.front ? reinterpret_cast<HWND>(uintptr_t(w.id)) : nullptr;
}
BOOL GetClientRect(HWND, RECT *r) {
  const lnx::GameWindow w = lnx::gameWindow();
  *r = {0, 0, w.w, w.h};
  return w.id != 0;
}
DWORD GetWindowThreadProcessId(HWND w, DWORD *pid) {
  if (pid) *pid = w ? GetCurrentProcessId() : 0;
  return w ? 1 : 0;
}

namespace input {
namespace {
bool s_pressed[256];
unsigned s_blockNext = 0, s_blockStanding = 0, s_btnPressed = 0;
Pad s_pad;
WORD s_padBefore = 0;
bool s_padUsed = false, s_curMoved = false;
float s_dx = 0, s_dy = 0;
int s_wheel = 0;
} // namespace

void init() {
  lnx::startX11();
  game::log(lnx::pv::loaded() ? "input: keyboard, mouse and controllers from PengVIn" : "input: X11 keyboard and mouse, controllers through evdev");
}
void shutdown() {}
void onKeyboard(DWORD, WORD, BYTE, BOOL, BOOL, BOOL, BOOL) {} // the thread sees the keys itself

void beginFrame() {
  lnx::startX11(); // heartbeat; starts it again after a long pause
  g_block = s_blockNext | s_blockStanding;
  g_blockAt = GetTickCount64();
  s_blockNext = 0;
  bool any = false;
  for (int i = 0; i < 256; ++i) any |= s_pressed[i] = g_press[i].exchange(0) > 0;
  s_padBefore = s_pad.buttons;
  {
    std::lock_guard<std::mutex> l(g_padLock);
    s_pad = g_padNow;
  }
  if (!g_front.load()) s_pad = Pad{};
  s_dx = float(g_mx.exchange(0));
  s_dy = float(g_my.exchange(0));
  s_wheel = int(g_wheel.exchange(0));
  s_btnPressed = g_btnPress.exchange(0);
  s_curMoved = g_curMoved.exchange(false);
  const Pad &p = s_pad;
  if (p.buttons || p.lx || p.ly || p.rx || p.ry || p.lt > 0.2f || p.rt > 0.2f) s_padUsed = true;
  else if (any || s_curMoved || s_btnPressed || fabsf(s_dx) + fabsf(s_dy) > 4.f) s_padUsed = false;
}

bool keyDown(int vk) {
  if (vk <= 0 || vk >= 256) return false;
  if (g_down[vk].load() && g_front.load()) return true; // PengVIn may name either
  if (vk == VK_SHIFT) return keyDown(VK_LSHIFT) || keyDown(VK_RSHIFT);
  if (vk == VK_CONTROL) return keyDown(VK_LCONTROL) || keyDown(VK_RCONTROL);
  if (vk == VK_MENU) return keyDown(VK_LMENU) || keyDown(VK_RMENU);
  return g_down[vk].load() && g_front.load();
}
bool keyPressed(int vk) { return vk > 0 && vk < 256 && s_pressed[vk]; }
const Pad &pad() { return s_pad; }
bool padDown(WORD bit) { return (s_pad.buttons & bit) != 0; }
bool padPressed(WORD bit) { return (s_pad.buttons & bit) && !(s_padBefore & bit); }
bool padInUse() { return s_pad.connected && s_padUsed; }
bool gameInFront() { return g_front.load(); }
bool mouseHookAlive() { return g_alive.load(); }
float mouseDX() { return s_dx; }
float mouseDY() { return s_dy; }
int mouseWheel() { return s_wheel / WHEEL_DELTA; }
void setMouseCapture(bool on) { g_capture = on; }
bool reshadeOverlayOpen() { return false; }
void setReShadeOverlayOpen(bool) {}
void blockGame(unsigned what) { s_blockNext |= what; }
void setStandingBlock(unsigned what) {
  s_blockStanding = what;
  g_block = s_blockNext | what;
  g_blockAt = GetTickCount64();
}
void keepAlive() {
  lnx::startX11();
  g_blockAt = GetTickCount64();
}
void setFullPause(bool active, int key1, int key2) {
  g_pauseKey1 = key1;
  g_pauseKey2 = key2;
  if (active) g_fullPauseReleased = false;
  g_fullPause = active;
}
bool fullPauseReleasedByKey() { return g_fullPauseReleased.exchange(false); }
void cursorFrame(bool want) {
  g_curOn = want && g_front.load();
  g_curAt = GetTickCount64();
}
bool cursorActive() { return pointerWanted() && g_front.load(); }
void cursorPos(float &fx, float &fy) {
  const lnx::GameWindow w = lnx::gameWindow();
  fx = w.w > 0 ? float(g_curX.load()) / float(w.w) : 0.f;
  fy = w.h > 0 ? float(g_curY.load()) / float(w.h) : 0.f;
}
bool cursorMoved() { return s_curMoved; }
bool mouseDown(unsigned bit) { return (g_btnDown.load() & bit) != 0; }
bool mousePressed(unsigned bit) { return (s_btnPressed & bit) != 0; }
} // namespace input
