// ViceEditor on Linux - a see-through window over the game's that takes no input
// (platform.h). It needs a desktop that blends windows, as nearly all do.
#include "pengvin.h"
#include "platform.h"

#include <xcb/shape.h>
#include <xcb/shm.h>
#include <xcb/xcb.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <sys/ipc.h>
#include <sys/shm.h>

namespace lnx {
struct Overlay::Impl {
  xcb_connection_t *c = nullptr;
  xcb_screen_t *screen = nullptr;
  xcb_visualid_t visual = 0;
  xcb_window_t win = 0;
  xcb_gcontext_t gc = 0;
  bool shown = false, shm = false;
  GameWindow at;
  xcb_shm_seg_t seg = 0;
  void *mem = nullptr;
  size_t size = 0;

  void dropShm() {
    if (seg) xcb_shm_detach(c, seg);
    if (mem) shmdt(mem);
    seg = 0;
    mem = nullptr;
    size = 0;
  }
  bool room(size_t n) {
    if (!shm) return false;
    if (n <= size) return true;
    dropShm();
    const int id = shmget(IPC_PRIVATE, n, IPC_CREAT | 0600);
    if (id < 0) return shm = false;
    mem = shmat(id, nullptr, 0);
    if (mem == reinterpret_cast<void *>(-1)) mem = nullptr;
    if (mem) {
      seg = xcb_generate_id(c);
      xcb_generic_error_t *e = xcb_request_check(c, xcb_shm_attach_checked(c, seg, uint32_t(id), 0));
      if (e) {
        free(e);
        seg = 0;
        dropShm();
      } else size = n;
    }
    shmctl(id, IPC_RMID, nullptr); // goes when both sides have let go
    return shm = mem != nullptr;
  }
};

Overlay::Overlay() : p_(new Impl) {
  if (pv::loaded()) return;
  int n = 0;
  p_->c = xcb_connect(nullptr, &n);
  if (xcb_connection_has_error(p_->c)) return;
  xcb_screen_iterator_t s = xcb_setup_roots_iterator(xcb_get_setup(p_->c));
  for (; n > 0 && s.rem; --n) xcb_screen_next(&s);
  p_->screen = s.data;
  for (xcb_depth_iterator_t d = xcb_screen_allowed_depths_iterator(p_->screen); d.rem; xcb_depth_next(&d))
    if (d.data->depth == 32)
      for (xcb_visualtype_iterator_t v = xcb_depth_visuals_iterator(d.data); v.rem && !p_->visual; xcb_visualtype_next(&v))
        if (v.data->_class == XCB_VISUAL_CLASS_TRUE_COLOR && v.data->red_mask == 0xFF0000) p_->visual = v.data->visual_id;
  const xcb_query_extension_reply_t *e = xcb_get_extension_data(p_->c, &xcb_shm_id);
  p_->shm = e && e->present;
}
Overlay::~Overlay() {
  if (p_->c) {
    if (!xcb_connection_has_error(p_->c)) p_->dropShm();
    xcb_disconnect(p_->c);
  }
  delete p_;
}
bool Overlay::ok() const { return pv::loaded() || (p_->visual && !xcb_connection_has_error(p_->c)); }

void Overlay::show(const GameWindow &o, const uint8_t *bgra, int w, int h) {
  if (!ok()) return;
  if (pv::loaded()) return pv::show(bgra, w, h);
  Impl &p = *p_;
  if (!p.win) {
    const xcb_colormap_t map = xcb_generate_id(p.c);
    xcb_create_colormap(p.c, XCB_COLORMAP_ALLOC_NONE, map, p.screen->root, p.visual);
    p.win = xcb_generate_id(p.c);
    const uint32_t v[] = {0, 0, 1, map}; // back pixel, border pixel, override redirect, colormap
    xcb_create_window(p.c, 32, p.win, p.screen->root, int16_t(o.x), int16_t(o.y), uint16_t(w), uint16_t(h), 0, XCB_WINDOW_CLASS_INPUT_OUTPUT,
                      p.visual, XCB_CW_BACK_PIXEL | XCB_CW_BORDER_PIXEL | XCB_CW_OVERRIDE_REDIRECT | XCB_CW_COLORMAP, v);
    xcb_shape_rectangles(p.c, XCB_SHAPE_SO_SET, XCB_SHAPE_SK_INPUT, 0, p.win, 0, 0, 0, nullptr); // clicks go through
    const char name[] = "ViceEditorOverlay\0ViceEditorOverlay";
    xcb_change_property(p.c, XCB_PROP_MODE_REPLACE, p.win, XCB_ATOM_WM_CLASS, XCB_ATOM_STRING, 8, sizeof(name), name);
    p.gc = xcb_generate_id(p.c);
    xcb_create_gc(p.c, p.gc, p.win, 0, nullptr);
    p.at = o;
  }
  if (o.x != p.at.x || o.y != p.at.y || o.w != p.at.w || o.h != p.at.h || !p.shown) {
    const uint32_t v[] = {uint32_t(o.x), uint32_t(o.y), uint32_t(w), uint32_t(h), XCB_STACK_MODE_ABOVE};
    xcb_configure_window(p.c, p.win, XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y | XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT |
                                         XCB_CONFIG_WINDOW_STACK_MODE, v);
    p.at = o;
  }
  if (!p.shown) xcb_map_window(p.c, p.win);
  p.shown = true;
  const size_t row = size_t(w) * 4, all = row * size_t(h);
  if (p.room(all)) {
    memcpy(p.mem, bgra, all);
    xcb_shm_put_image(p.c, p.win, p.gc, uint16_t(w), uint16_t(h), 0, 0, uint16_t(w), uint16_t(h), 0, 0, 32, XCB_IMAGE_FORMAT_Z_PIXMAP, 0, p.seg, 0);
  } else { // in strips a request can hold
    const int most = std::max(1, int((size_t(xcb_get_maximum_request_length(p.c)) * 4 - 64) / row));
    for (int y = 0; y < h; y += most) {
      const int n = std::min(most, h - y);
      xcb_put_image(p.c, XCB_IMAGE_FORMAT_Z_PIXMAP, p.win, p.gc, uint16_t(w), uint16_t(n), 0, int16_t(y), 0, 32, uint32_t(row * size_t(n)), bgra + row * size_t(y));
    }
  }
  // The server has read it all once it answers this: the memory is ours again.
  free(xcb_get_input_focus_reply(p.c, xcb_get_input_focus(p.c), nullptr));
  while (xcb_generic_event_t *e = xcb_poll_for_event(p.c)) free(e);
}

void Overlay::hide() {
  if (pv::loaded()) return pv::hide();
  if (!p_->shown) return;
  xcb_unmap_window(p_->c, p_->win);
  xcb_flush(p_->c);
  p_->shown = false;
}
} // namespace lnx
