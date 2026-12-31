// ViceEditor - how the game's own functions are called, and how it calls ours.
// The game is Windows code in every runner, a native Linux one included; there
// our compiler has to be told.
#pragma once
#include "vise.h"
#ifdef _WIN32
#define GAME_ABI
#else
#define GAME_ABI __attribute__((ms_abi))
#endif

// Whether there are hooks at all.
inline bool canHook(const vise_host_api_v1 *host) {
#ifdef _WIN32
  return host && host->abi_minor >= 6 && host->register_hook;
#else
  return host != nullptr;
#endif
}

// Puts a detour in front of a game function: VISE's hooks, or our own on Linux,
// where VISE has none (src/linux/hooks.cpp).
#ifdef _WIN32
inline vise_status_t placeHook(const vise_host_api_v1 *host, const vise_hook_desc_v1 *d, vise_handle_t *h) {
  return host->register_hook(host->ctx, d, h);
}
#else
vise_status_t placeHook(const vise_host_api_v1 *host, const vise_hook_desc_v1 *d, vise_handle_t *h);
#endif
