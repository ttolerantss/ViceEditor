// ViceEditor on Linux - see fiber.h. On ucontext, as VISE's own are.
#include "fiber.h"

#include <asm/prctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <ucontext.h>
#include <unistd.h>

namespace {
struct Fiber {
  ucontext_t at{};
  void (*fn)(void *) = nullptr;
  void *arg = nullptr;
  uintptr_t low = 0, high = 0; // its stack; none for the thread's own
};

// Windows keeps the running stack's ends in the thread's block (gs:[8] and gs:[0x10]),
// and a fiber switch changes them. The game's functions with large frames read them
// (__chkstk): on a stack that isn't between them they take it for one that has to
// grow, and write a zero into page after page below the thread's real stack.
struct Ends { uintptr_t high, low; }; // as they lie there
Ends *endsHere() { // null: a thread without such a block
  uintptr_t teb = 0;
  if (syscall(SYS_arch_prctl, ARCH_GET_GS, &teb) != 0 || !teb) return nullptr;
  uintptr_t f[7] = {}; // up to its pointer to itself
  const iovec to{f, sizeof(f)}, from{reinterpret_cast<void *>(teb), sizeof(f)};
  if (process_vm_readv(getpid(), &to, 1, &from, 1, 0) != ssize_t(sizeof(f)) || f[6] != teb || f[2] >= f[1]) return nullptr;
  return reinterpret_cast<Ends *>(teb + 8);
}
// Looked up anew after each switch: a fiber may come back on another thread.
thread_local Fiber *t_now = nullptr;
__attribute__((noinline)) Fiber *now() {
  __asm__ volatile("");
  return t_now;
}
__attribute__((noinline)) void setNow(Fiber *f) {
  __asm__ volatile("");
  t_now = f;
}
void enter(unsigned hi, unsigned lo) {
  Fiber *f = reinterpret_cast<Fiber *>(uintptr_t(hi) << 32 | lo);
  f->fn(f->arg); // never returns
}
} // namespace

void *ConvertThreadToFiber(void *) {
  setNow(new Fiber);
  return now();
}
BOOL ConvertFiberToThread() {
  delete now();
  setNow(nullptr);
  return TRUE;
}
BOOL IsThreadAFiber() { return now() != nullptr; }
void *GetCurrentFiber() { return now(); }
void *CreateFiber(SIZE_T, void (*fn)(void *), void *arg) {
  constexpr size_t kStack = 8u << 20, kGuard = 65536; // only what is used takes memory
  void *m = mmap(nullptr, kStack, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  if (m == MAP_FAILED) return nullptr;
  mprotect(m, kGuard, PROT_NONE);
  auto *f = new Fiber;
  f->fn = fn;
  f->arg = arg;
  getcontext(&f->at);
  f->at.uc_stack.ss_sp = m;
  f->at.uc_stack.ss_size = kStack;
  f->low = reinterpret_cast<uintptr_t>(m) + kGuard;
  f->high = reinterpret_cast<uintptr_t>(m) + kStack;
  f->at.uc_link = nullptr;
  const uintptr_t p = reinterpret_cast<uintptr_t>(f);
  makecontext(&f->at, reinterpret_cast<void (*)()>(&enter), 2, unsigned(p >> 32), unsigned(p));
  return f;
}
void SwitchToFiber(void *to) {
  Fiber *from = now(), *next = static_cast<Fiber *>(to);
  if (Ends *e = endsHere()) {
    if (!from->fn) from->low = e->low, from->high = e->high; // the thread's own, to put back
    if (next->high) *e = {next->high, next->low};
  }
  setNow(next);
  swapcontext(&from->at, &next->at);
}
