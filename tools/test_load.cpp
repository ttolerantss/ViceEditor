// Loads ViceEditor.so with a stand-in for VISE and a window for the game: init,
// ticks, the editor opened with its key and used, shutdown. Every native answers
// 0 and there is no game image, so this says nothing about recording or playback.
//   test_load path/to/ViceEditor.so [seconds to leave the editor up]
// Presses keys: run it on an X server of its own (Xvfb). tools/test.sh does.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <initializer_list>
#include <unistd.h>
#include <xcb/xcb.h>
#include <xcb/xtest.h>
#include "vise.h"

static vise_tick_fn g_tick; static void *g_tickUser;
static unsigned g_natives;
static void hLog(void *, vise_log_level_t, vise_str_view_t m) { printf("  log: %.*s\n", int(m.len), m.data); }
static vise_status_t hTick(void *, vise_tick_fn f, void *u, vise_handle_t *h) { g_tick = f; g_tickUser = u; *h = {1, 1}; return VISE_OK; }
static vise_status_t hUntick(void *, vise_handle_t) { g_tick = nullptr; return VISE_OK; }
static vise_status_t hCap(void *, vise_str_view_t n, int32_t *p) { *p = n.len == 7 && !memcmp(n.data, "natives", 7); return VISE_OK; } // as on Linux: no hooks, no menu
static vise_status_t hNative(void *, uint64_t, vise_native_ctx_v1 *c) { ++g_natives; c->return_count = 4; memset(c->returns, 0, sizeof(c->returns)); return VISE_OK; }
static vise_status_t hImage(void *, vise_target_image_info_v1 *) { return VISE_ERR_UNAVAILABLE; }

static xcb_connection_t *c;
static xcb_window_t g_win, g_root;
static void frame() { // the "game" draws
  static uint32_t n = 0;
  static xcb_gcontext_t gc = 0;
  if (!gc) xcb_create_gc(c, gc = xcb_generate_id(c), g_win, 0, nullptr);
  const uint32_t col = 0x465A78 + (++n & 1);
  xcb_change_gc(c, gc, XCB_GC_FOREGROUND, &col);
  const xcb_rectangle_t r{0, 0, 1280, 720};
  xcb_poly_fill_rectangle(c, g_win, gc, 1, &r);
  xcb_flush(c);
}
static void run(int n) {
  for (int i = 0; i < n && g_tick; ++i) {
    frame();
    g_tick(g_tickUser, 0.016);
    usleep(16000);
  }
}
static void key(int evdev) {
  for (uint8_t t : {XCB_KEY_PRESS, XCB_KEY_RELEASE}) {
    xcb_test_fake_input(c, t, uint8_t(evdev + 8), XCB_CURRENT_TIME, XCB_NONE, 0, 0, 0);
    xcb_flush(c);
    run(4);
  }
}
static bool overlay() { // the editor's window: up, on top, as large as the game's
  bool up = false;
  xcb_query_tree_reply_t *t = xcb_query_tree_reply(c, xcb_query_tree(c, g_root), nullptr);
  const int n = t ? xcb_query_tree_children_length(t) : 0;
  if (n) {
    const xcb_window_t w = xcb_query_tree_children(t)[n - 1];
    auto *a = xcb_get_window_attributes_reply(c, xcb_get_window_attributes(c, w), nullptr);
    auto *g = xcb_get_geometry_reply(c, xcb_get_geometry(c, w), nullptr);
    up = a && g && w != g_win && a->map_state == XCB_MAP_STATE_VIEWABLE && g->depth == 32 && g->width == 1280 && g->height == 720;
    free(a);
    free(g);
  }
  free(t);
  return up;
}

int main(int argc, char **argv) {
  setvbuf(stdout, nullptr, _IONBF, 0);
  if (argc < 2) return puts("usage: test_load ViceEditor.so [seconds]"), 2;
  c = xcb_connect(nullptr, nullptr);
  if (xcb_connection_has_error(c)) return puts("FAIL: no X server"), 1;
  g_root = xcb_setup_roots_iterator(xcb_get_setup(c)).data->root;
  g_win = xcb_generate_id(c);
  xcb_create_window(c, XCB_COPY_FROM_PARENT, g_win, g_root, 0, 0, 1280, 720, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT, XCB_COPY_FROM_PARENT, 0, nullptr);
  auto *a = xcb_intern_atom_reply(c, xcb_intern_atom(c, 0, 11, "_NET_WM_PID"), nullptr);
  const uint32_t pid = uint32_t(getpid());
  xcb_change_property(c, XCB_PROP_MODE_REPLACE, g_win, a->atom, XCB_ATOM_CARDINAL, 32, 1, &pid);
  free(a);
  xcb_map_window(c, g_win);
  xcb_flush(c);
  usleep(200000);
  xcb_set_input_focus(c, XCB_INPUT_FOCUS_PARENT, g_win, XCB_CURRENT_TIME);
  xcb_flush(c);

  void *m = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL); // as VISE does
  if (!m) return printf("FAIL: %s\n", dlerror()), 1;
  auto init = reinterpret_cast<vise_plugin_entry_fn>(dlsym(m, "vise_plugin_init"));
  auto stop = reinterpret_cast<vise_plugin_shutdown_fn>(dlsym(m, "vise_plugin_shutdown"));
  if (!init || !stop) return puts("FAIL: exports missing"), 1;
  static vise_host_api_v1 h{};
  h.size = sizeof(h); h.abi_major = VISE_ABI_MAJOR; h.abi_minor = VISE_ABI_MINOR; h.ctx = &h;
  h.log = hLog; h.register_tick = hTick; h.unregister_tick = hUntick; h.query_capability = hCap;
  h.invoke_native = hNative; h.target_image = hImage;
  vise_plugin_info_v1 info{};
  const vise_status_t st = init(&h, &info);
  if (st != VISE_OK || !g_tick) return printf("FAIL: init said %s\n", vise_status_name(st)), 1;
  printf("init ok: %.*s\n", int(info.name.len), info.name.data);
  run(60);
  const bool before = overlay();
  printf("60 ticks ok: %u natives called; editor window: %s\n", g_natives, before ? "shown" : "none");
  key(64); // F6
  run(60);
  const bool shown = overlay();
  printf("after F6: editor window: %s\n", shown ? "shown" : "none");
  if (argc > 2) run(atoi(argv[2]) * 60);
  key(108); // down
  key(108);
  run(30);
  const bool still = overlay();
  key(1); // Esc, back to the game
  run(60);
  key(28);
  run(60);
  printf("after Down, Down: %s; after Esc, Enter: %s\n", still ? "shown" : "none", overlay() ? "shown" : "none");
  stop(&h);
  usleep(200000);
  puts("shutdown ok");
  const bool ok = !before && shown && still;
  puts(ok ? "PASS" : "FAIL");
  return ok ? 0 : 1;
}
