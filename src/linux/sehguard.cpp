// ViceEditor on Linux - what is behind VE_TRY (src/seh.h).
//
// Most runners: a signal handler of ours that jumps back to the block.
// PengVIn: its own handlers must see a fault first (a write to memory it watches is
// one, and no mistake), so its run_guarded catches ours. That guards a function it
// calls, not a block. So it is called on a small stack of its own, and the function it
// calls switches back to the block's: the guard stays up until the block is left, and
// after a fault run_guarded returns on that small stack, which jumps to the block.
#include "../seh.h"
#include "pengvin.h"

#include <csignal>
#include <mutex>
#include <sys/mman.h>

namespace lnx {
struct SehSide {
  void *rsp = nullptr, *main = nullptr; // where the other one stopped
  uint8_t *top = nullptr;
  SehGuard *guard = nullptr;
  const pengvin_host_api_t *host = nullptr;
  bool entered = false, faulted = false;
};
namespace {
// Reached from a signal handler: no lazy allocation of the thread's block.
__thread SehGuard *t_guard __attribute__((tls_model("initial-exec"))) = nullptr;
struct sigaction g_segv, g_bus;

void onFault(int sig, siginfo_t *info, void *context) {
  if (SehGuard *g = t_guard) {
    t_guard = g->before; // a fault in the handling block is the outer one's
    siglongjmp(g->env, 1);
  }
  // Not ours: VISE's and the runner's own handlers come next.
  const struct sigaction &was = sig == SIGBUS ? g_bus : g_segv;
  if (was.sa_flags & SA_SIGINFO) {
    if (was.sa_sigaction) return was.sa_sigaction(sig, info, context);
  } else if (was.sa_handler != SIG_DFL && was.sa_handler != SIG_IGN) {
    return was.sa_handler(sig);
  }
  signal(sig, SIG_DFL); // the instruction runs again, and the process ends as it would have
}

constexpr int kDeep = 8; // guards within guards, a thread
constexpr size_t kStack = 256u << 10, kPage = 4096;
__thread SehSide *t_side[kDeep] = {};
__thread int t_deep = 0;

extern "C" void veSwitch(void **save, void *to);
__asm__(".text\n.p2align 4\n.hidden veSwitch\n.globl veSwitch\n.type veSwitch,@function\nveSwitch:\n"
        "push %rbp\npush %rbx\npush %r12\npush %r13\npush %r14\npush %r15\n"
        "mov %rsp,(%rdi)\nmov %rsi,%rsp\n"
        "pop %r15\npop %r14\npop %r13\npop %r12\npop %rbx\npop %rbp\nret\n.size veSwitch,.-veSwitch\n");

void guarded(uintptr_t arg) {
  SehSide *s = reinterpret_cast<SehSide *>(arg);
  s->entered = true;
  veSwitch(&s->rsp, s->main); // the block runs; back here once it is left
}
thread_local SehSide *t_starting = nullptr;
void side() {
  SehSide *s = t_starting;
  uint32_t signal = 0;
  uintptr_t at = 0;
  s->host->memory_ext.run_guarded(s->host->memory_ext.ctx, guarded, reinterpret_cast<uintptr_t>(s), &signal, &at);
  if (s->entered && signal) {
    s->faulted = true;
    siglongjmp(s->guard->env, 1);
  }
  veSwitch(&s->rsp, s->main); // left as it should be, or never guarded
  __builtin_trap();
}
SehSide *sideFor(int deep) {
  SehSide *&s = t_side[deep];
  if (!s) {
    void *m = mmap(nullptr, kStack, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (m == MAP_FAILED) return nullptr;
    mprotect(m, kPage, PROT_NONE);
    s = new SehSide;
    s->top = static_cast<uint8_t *>(m) + kStack;
  }
  return s;
}
} // namespace

__attribute__((noinline)) SehGuard::SehGuard() : before(t_guard) {
  if (!pv::loaded()) {
    t_guard = this;
    return;
  }
  const pengvin_host_api_t *h = pv::host();
  if (!h || t_deep >= kDeep) return;
  SehSide *s = sideFor(t_deep);
  if (!s) return;
  s->guard = this;
  s->host = h;
  s->entered = s->faulted = false;
  void **frame = reinterpret_cast<void **>(s->top) - 8; // six registers, where to go, and a return address' place
  for (int i = 0; i < 8; ++i) frame[i] = nullptr;
  frame[6] = reinterpret_cast<void *>(&side);
  s->rsp = frame;
  t_starting = s;
  veSwitch(&s->main, s->rsp);
  if (!s->entered) return;
  side_ = s;
  ++t_deep;
}
__attribute__((noinline)) SehGuard::~SehGuard() {
  if (side_) {
    --t_deep;
    if (!side_->faulted) veSwitch(&side_->main, side_->rsp);
  } else if (!pv::loaded()) t_guard = before;
}

void installSehHandler() {
  if (pv::loaded()) return;
  static std::once_flag once;
  std::call_once(once, [] {
    struct sigaction a {};
    a.sa_sigaction = onFault;
    // NODEFER: we leave by a jump, which doesn't unblock the signal.
    a.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER;
    sigemptyset(&a.sa_mask);
    sigaction(SIGSEGV, nullptr, &g_segv);
    sigaction(SIGBUS, nullptr, &g_bus);
    sigaction(SIGSEGV, &a, nullptr);
    sigaction(SIGBUS, &a, nullptr);
  });
}
} // namespace lnx
