// ViceEditor on Linux - detours in the game's code. VISE's Linux core has no
// "hooks" capability, so ViceEditor places its own: a jump over the function's
// first instructions to a page near by, which goes on to the detour; those
// instructions, moved there, are the way to call the original. PengVIn places them
// for its mods itself.
#include "../gameabi.h"
#include "../seh.h"
#include "pengvin.h"

#include <cstdio>
#include <cstring>
#include <mutex>
#include <sys/mman.h>
#include <unistd.h>

VISE_PLUGIN_ENTRY_LINKAGE void *getGameBase();
void hostLog(const char *fmt, ...);

namespace {
std::mutex g_lock;

// Whole instructions at the start of a function, 5 bytes or more of them. Only
// kinds that work the same anywhere; 0 when there is another among them.
size_t movable(const uint8_t *b, size_t have) {
  size_t n = 0;
  while (n < 5) {
    const uint8_t *p = b + n;
    if (have - n < 7) return 0;
    if (p[0] >= 0x50 && p[0] <= 0x57) n += 1;                               // push
    else if (p[0] == 0x41 && p[1] >= 0x50 && p[1] <= 0x57) n += 2;          // push r8-r15
    else if (p[0] == 0x48 && p[1] == 0x83 && p[2] == 0xEC) n += 4;          // sub rsp, 8 bits
    else if (p[0] == 0x48 && p[1] == 0x81 && p[2] == 0xEC) n += 7;          // sub rsp, 32 bits
    else if (p[0] == 0x83 && p[1] == 0xF9) n += 3;                          // cmp ecx, 8 bits
    else if (p[0] == 0x0F && p[1] == 0x94 && p[2] == 0xC0) n += 3;          // sete al
    else return 0;
  }
  return n;
}

void jumpTo(uint8_t *at, const void *to) { // jmp [rip+0], and the address
  const uint8_t op[6] = {0xFF, 0x25, 0, 0, 0, 0};
  memcpy(at, op, 6);
  memcpy(at + 6, &to, 8);
}

// A free page a 32-bit jump away.
uint8_t *pageNear(uintptr_t target, size_t page) {
  for (uintptr_t away = 0x10000; away < 0x70000000; away += away < 0x1000000 ? 0x10000 : 0x400000)
    for (int up = 0; up < 2; ++up) {
      if (!up && target < away + 0x10000) continue;
      const uintptr_t at = (up ? target + away : target - away) & ~(uintptr_t(page) - 1);
      void *p = mmap(reinterpret_cast<void *>(at), page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
      if (p == MAP_FAILED) continue;
      if (reinterpret_cast<uintptr_t>(p) == at) return static_cast<uint8_t *>(p);
      munmap(p, page); // a kernel that doesn't know the flag
    }
  return nullptr;
}

int protectionOf(uintptr_t at) {
  int prot = -1;
  if (FILE *f = fopen("/proc/self/maps", "r")) {
    char line[512], perm[8];
    unsigned long a, b;
    while (fgets(line, sizeof(line), f))
      if (sscanf(line, "%lx-%lx %7s", &a, &b, perm) == 3 && at >= a && at < b) {
        prot = (perm[0] == 'r' ? PROT_READ : 0) | (perm[1] == 'w' ? PROT_WRITE : 0) | (perm[2] == 'x' ? PROT_EXEC : 0);
        break;
      }
    fclose(f);
  }
  return prot;
}

bool startsWith(const uint8_t *at, const uint8_t *bytes, size_t n) {
  VE_TRY {
    return memcmp(at, bytes, n) == 0;
  }
  VE_EXCEPT(1) {
    return false;
  }
}
} // namespace

vise_status_t placeHook(const vise_host_api_v1 *, const vise_hook_desc_v1 *d, vise_handle_t *h) {
  uint8_t *base = static_cast<uint8_t *>(getGameBase());
  if (!base) return VISE_ERR_UNAVAILABLE;
  if (!d || !d->detour || !d->expected || !h) return VISE_ERR_INVALID_ARG;
  std::lock_guard<std::mutex> lock(g_lock);
  uint8_t *target = base + d->target_rva;
  if (lnx::pv::loaded()) { // PengVIn's, which other mods share: the same function can have several
    const pengvin_host_api_t *p = lnx::pv::host();
    if (!p) return VISE_ERR_UNAVAILABLE;
    // The game's own bytes, whoever has a detour there already; from its file, so all are compared.
    uint8_t own[32];
    const size_t all = d->expected_len < sizeof(own) ? d->expected_len : sizeof(own);
    const bool same = p->detours_more.original_bytes(p->detours_more.ctx, reinterpret_cast<uintptr_t>(target), own, all)
                          ? memcmp(own, d->expected, all) == 0
                          : startsWith(target, d->expected, all);
    if (!same) return VISE_ERR_NOT_FOUND;
    static uintptr_t s_none[16]; // for a detour that never calls the original
    pengvin_detour_desc_t c{};
    c.size = sizeof(c);
    c.target = reinterpret_cast<uintptr_t>(target);
    c.expected_len = movable(d->expected, d->expected_len); // it takes whole instructions only
    c.expected = c.expected_len ? d->expected : nullptr;
    c.detour = reinterpret_cast<uintptr_t>(d->detour);
    c.out_original = d->original ? reinterpret_cast<uintptr_t *>(d->original) : s_none;
    uint64_t link = 0;
    const uint32_t st = p->detours.install(p->detours.ctx, &c, &link);
    if (st) {
      hostLog("hooks: PengVIn refused the one at 0x%llX (%u)", static_cast<unsigned long long>(d->target_rva), st);
      return VISE_ERR_UNAVAILABLE;
    }
    static uint32_t s_pv = 0;
    *h = {++s_pv, 1};
    return VISE_OK;
  }
  if (!startsWith(target, d->expected, d->expected_len)) return VISE_ERR_NOT_FOUND;
  const size_t n = movable(d->expected, d->expected_len);
  // Written as one 8-byte store, so no thread can run half of it.
  const uintptr_t at = reinterpret_cast<uintptr_t>(target);
  if (!n || (at & 63) > 56) return VISE_ERR_NOT_SUPPORTED;
  const size_t page = size_t(sysconf(_SC_PAGESIZE));
  uint8_t *tramp = pageNear(at, page);
  if (!tramp) return VISE_ERR_OUT_OF_MEMORY;
  memset(tramp, 0xCC, page);
  memcpy(tramp, target, n);
  jumpTo(tramp + n, target + n);
  jumpTo(tramp + 32, d->detour);
  if (mprotect(tramp, page, PROT_READ | PROT_EXEC) != 0) {
    munmap(tramp, page);
    return VISE_ERR_UNAVAILABLE;
  }
  if (d->original) *d->original = tramp;
  uint64_t patch;
  memcpy(&patch, target, 8);
  const int32_t to = int32_t(tramp + 32 - (target + 5));
  reinterpret_cast<uint8_t *>(&patch)[0] = 0xE9;
  memcpy(reinterpret_cast<uint8_t *>(&patch) + 1, &to, 4);
  uint8_t *first = reinterpret_cast<uint8_t *>(at & ~(uintptr_t(page) - 1));
  const size_t span = size_t(target + 8 - first) > page ? page * 2 : page;
  const int was = protectionOf(at);
  if (was < 0 || mprotect(first, span, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
    if (d->original) *d->original = nullptr;
    munmap(tramp, page);
    return VISE_ERR_UNAVAILABLE;
  }
  __atomic_store_n(reinterpret_cast<uint64_t *>(target), patch, __ATOMIC_SEQ_CST);
  mprotect(first, span, was);
  static uint32_t s_id = 0;
  *h = {++s_id, 1}; // never taken out: the plugin stays for the life of the process
  return VISE_OK;
}
