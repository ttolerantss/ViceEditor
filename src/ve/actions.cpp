// ViceEditor - keeping the game's actions from the player (see actions.h).
#include "actions.h"
#include "gameabi.h"
#include "seh.h"
#include "game.h"
#include "nat.h"
#include "paths.h"

#include <windows.h>

namespace ve::actions {
namespace {

constexpr uint64_t kPadRva = 0x00A335D0u; // the pad natives' own way to a player's controls
constexpr uint8_t kPadBytes[16] = {0x85, 0xC9, 0x75, 0x07, 0x31, 0xC9, 0xE9, 0x15,
                                   0x00, 0x00, 0x00, 0x83, 0xF9, 0x01, 0x75, 0x07};
constexpr size_t kTable = 0x2C0;
constexpr int kMost = 2048;
uint32_t g_all[kMost];
int g_count = 0;

int read(uintptr_t base) { // SEH only. -1 = fault, -2 = another build
  VE_TRY {
    if (memcmp(reinterpret_cast<const void *>(base + kPadRva), kPadBytes, sizeof(kPadBytes)) != 0) return -2;
    const uint8_t *pad = reinterpret_cast<const uint8_t *(GAME_ABI *)(int)>(base + kPadRva)(0);
    return pad ? collect(pad + kTable, g_all, kMost) : 0;
  } VE_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
    return -1;
  }
}

} // namespace

void blockThisFrame() {
  static bool s_read = false;
  if (!s_read) {
    s_read = true;
    const uintptr_t base = reinterpret_cast<uintptr_t>(getGameBase());
    const int n = base && paths::iniInt("BlockAllActions", 1) == 1 ? read(base) : 0;
    g_count = n > 0 ? n : 0;
    game::log("input: %d of the game's actions are kept off in the editor%s", g_count,
              n == -2 ? " (this game build differs; the short list only)" : n == -1 ? " (reading them faulted; the short list only)" : "");
  }
  nat::blockGameplayThisFrame(); // the short list: works without the table
  for (int i = 0; i < g_count; ++i) nat::disableControl(0, g_all[i]);
}

} // namespace ve::actions
