// ViceEditor on Linux - PengVIn, when it is what loaded us (pengvin.cpp). It then does
// what X11, a signal handler of ours, evdev and posix_spawn do under other runners.
#pragma once
#include "pengvin_mod.h"

#include <cstdint>
#include <string>
#include <vector>

struct vise_hook_desc_v1;
struct vise_handle;

namespace lnx::pv {

const pengvin_host_api_t *host(); // null: another runner, or it is shutting down
bool loaded();                    // PengVIn loaded us, now and until the end

std::string dataDir(); // the mod's own folder for what it makes

// Programs: PengVIn has a helper that starts them. As lnx::spawn; ids are our own.
int spawn(const std::vector<std::string> &args, int in, int out, int err);
int ended(int id, bool wait); // 0 still going, 1 it said 0, 2 it failed

// The editor's picture, premultiplied BGRA; and where the picture is.
void show(const uint8_t *bgra, int w, int h);
void hide();

// Where input goes (input_linux.cpp).
void onKey(int vk, bool down, bool repeat);
void onMouse(unsigned buttons, int dx, int dy, int notches);
uint32_t onPad(uint32_t slot, bool connected, pengvin_pad_t *pad); // what the game isn't to see
void onTick();
void onSize(int w, int h);
bool mouseTaken();

} // namespace lnx::pv
