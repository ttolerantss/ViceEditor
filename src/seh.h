// ViceEditor - catching a bad read or write of the game's memory.
//   VE_TRY { ... } VE_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { ... }
// Windows: __try / __except. Linux has no such thing: a signal handler jumps back
// to the block (src/linux/sehguard.cpp). As with __try, no C++ objects with
// destructors may live in the block.
#pragma once
#ifdef _WIN32
#define VE_TRY __try
#define VE_EXCEPT(filter) __except (filter)
#else
#include <csetjmp>
namespace lnx {
struct SehSide;
struct SehGuard {
  sigjmp_buf env;
  SehGuard *before;
  SehGuard();
  ~SehGuard();
private:
  SehSide *side_ = nullptr; // under PengVIn
};
void installSehHandler(); // once, at plugin init
} // namespace lnx
#define VE_TRY if (::lnx::SehGuard veGuard_; sigsetjmp(veGuard_.env, 0) == 0)
#define VE_EXCEPT(filter) else
#endif
